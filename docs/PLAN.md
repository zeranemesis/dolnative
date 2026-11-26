# Plan

## Étape 1 : état de l'art (fait le 2026-11-26)

Projets lus :

| Projet | Licence | Ce qu'il fait | Utilisable ? |
|---|---|---|---|
| DolRecomp (ExpansionPak) | GPL-3.0 | Traducteur PowerPC → C ou LLVM. Gère les DOL, les REL et les paired singles. | Pas tel quel, voir ci-dessous. |
| ModernGekko | GPL-3.0 | Runtime dérivé de Dolphin, avec repli sur l'interpréteur. | Non : émulation. |
| GXRuntime | GPL-3.0 | Runtime avec périphériques (VI/PI/DSP/SI/EXI) et lecture de la FIFO GX. | Non : émulation du matériel. |
| wiiparty-recomp | GPL-3.0 | Wii Party : GPU, DSP, IOS et FIFO réimplémentés sous le code traduit. | Non : émulation du matériel. |
| XenonRecomp (hedge-dev) | MIT | PowerPC 64 bits (Xbox 360) → C++, une fonction C++ par fonction du jeu, appels directs. | Oui, comme base. |

Essai de DolRecomp sur Mario Party 4 (le `dolrecomp.exe` de
`Documents\ModernGekko-Template`, backend C) :

- Le `main.dol` du disque (GMPE01 Rev 1, SHA-1 64b42eac…) est identique à
  celui que produit la décomp (`config/GMPE01_01/build.sha1`). La décomp sert
  donc de référence exacte.
- 3 469 fonctions nommées depuis `symbols.txt`. Traduction en 0,3 s : 72 Mo de C
  en 72 fichiers.
- Le C produit est un **exécuteur de blocs**. Chaque `bl` fait
  `ctx->pc = cible; return;` vers un répartiteur, et chaque bloc décompte des
  cycles (`ctx->downcount`). On a donc un ordonnanceur d'émulateur, pas des
  fonctions qui s'appellent entre elles.
- Il reste 298 `ppc_fallback_instruction`, surtout des `mfspr`/`mtspr` et des
  opérations de cache, dans le SDK.

**Décision :** partir de XenonRecomp (MIT, comme ctrnative). Il traduit en
fonctions C++ qui s'appellent directement, ce qui suppose de connaître les
limites des fonctions. Ici on les a : `symbols.txt` de la décomp. Il faut
l'adapter au Gekko :

- registres et adresses sur 32 bits, mémoire de 24 Mo en big-endian ;
- paired singles (`ps_*`) et `psq_l`/`psq_st` avec les registres GQR ;
- arrondi en simple précision (`frsp`, `fmadds`, `fres`, `frsqrte`), à
  comparer avec la décomp ;
- REL : chaque module traduit à une adresse de chargement fixe, relocations
  appliquées au chargement.

DolRecomp (GPL) ne sert que de référence pour vérifier le comportement des
instructions : aucun code n'en est copié.

## Étape 2 : traduire le `main.dol` de MP4 (fait le 2026-11-26)

Finalement, pas de fork : XenonRecomp est écrit pour le 64 bits et repose sur
le désassembleur de binutils, si bien que l'adapter coûtait autant qu'une
réécriture. `tools/recomp.py` (Python, sans dépendance) reprend son modèle :
une fonction C par fonction du jeu, des appels directs, `blr` devient
`return`.

- Limites des fonctions : `tools/symbols_to_map.py`. Tables de `switch` : les
  objets `jumptable_*` de `symbols.txt`, traduits en `switch (ctr)`.
- Fonctions à plusieurs entrées (`__save_gpr`/`__restore_gpr` de
  CodeWarrior) : une fonction C par point d'entrée.
- Appels par pointeur : `ppc_call_indirect`, une recherche dans la table des
  fonctions. Une adresse qui n'est pas une fonction est une erreur fatale :
  il n'y a pas d'interpréteur.
- Une fonction qui contient une seule instruction intraduisible n'est jamais
  traduite à moitié. Elle devient `ppc_fatal` et figure dans `report.txt`
  comme « à remplacer en natif ».

Résultat sur MP4 : 3 497 fonctions (3 469 + 28 points d'entrée) traduites en
1,2 s. Le C fait 19 Mo et `game.dll` 7,5 Mo, compilée par clang-cl en 19 s,
sans erreur ni avertissement. Deux fonctions sont intraduisibles, toutes deux
du débogueur MetroTRK (`_kerent`, `__OSDBJump`), et ne seront jamais
appelées.

`report.txt` liste aussi 263 fonctions qui touchent au matériel ou à l'état
privilégié : registres `0xCC00xxxx`, MSR, SPR, `rfi`, `sc`. Ce sont surtout
GX (82), DVD, OS, AI, SI, EXI et DSP. C'est la liste de travail de l'étape 3.

Tests : `tests/run_tests.ps1`, 12 extraits assemblés à la main (rotations,
retenue, soustraction 64 bits, `bdnz`, `psq_l`/`psq_st` quantifiés,
`ps_merge` sur lui-même, `fctiwz`, CR, division par zéro, `stwu`, `fmadds`,
appel direct) : tous passent.

Limites connues, marquées `shortcut:` dans le code :
- `fres`/`frsqrte` donnent la valeur exacte et non l'estimation du Gekko ;
- les modes d'arrondi de FPSCR ne sont pas appliqués à l'hôte ;
- les adresses matérielles tombent dans la RAM sans erreur (ajouter une
  build vérifiée pendant l'étape 3) ;
- `blr` vaut toujours `return` : un `longjmp` maison (`mtlr` suivi de `blr`
  vers une autre adresse) devra être remplacé en natif ;
- les formes « overflow » (`addo`, etc.) sont refusées (MP4 n'en a pas).

Recette :

```powershell
python tools\symbols_to_map.py <decomp>\config\GMPE01_01\symbols.txt main.map
python tools\recomp.py <disque>\sys\main.dol main.map <out> --symbols <decomp>\config\GMPE01_01\symbols.txt
.\tools\build.ps1 <out>
```

## Étape 3 : runtime natif (en cours)

Fait le 2026-11-26 :

- `runtime/host.c` charge le DOL depuis l'ISO, prépare la mémoire basse comme
  l'IPL et l'apploader (bloc d'amorçage, horloges, taille mémoire), puis
  lance `__start`.
- `PPC_NATIVE(nom)` remplace la fonction du même nom :
  `tools/recomp.py --natives runtime` renomme la traduction en `<nom>_orig`.
- Un accès à `0xCC00xxxx` arrête le jeu en nommant la fonction appelante :
  c'est ainsi qu'on trouve la fonction suivante à remplacer.
- Natifs écrits :
  - OS : `OSInit` sans le matériel, `OSReport`/`OSPanic` avec les arguments
    du jeu ;
  - DVD : FST, lectures directes dans l'ISO, callbacks différés jusqu'au
    point d'attente suivant ;
  - VI : retrace à 59,94 Hz, callbacks avant et après le retrace ;
  - PAD : port 1 branché, rien d'appuyé.
- `tools/game.ps1` enchaîne traduction, compilation et lancement.

MP4 passe `__start`, `OSInit`, `DVDInit`, `VIInit` et `PADInit`, puis
s'arrête dans `GXSetCPUFifo` (`HuSysInit`).

Reste à faire :

- GX → Aurora, avec une fenêtre ;
- threads (`OSCreateThread`) et `gcsetjmp`/`gclongjmp` sur des fibres ;
- audio (AI, AR, DSP et la bibliothèque msm de MP4) ;
- CARD ;
- entrées clavier et manette.

Mémoire, threads de l'OS (`OSCreateThread`… sur de vrais threads ou des
fibres), et remplacement des fonctions du SDK par leur nom : GX → Aurora,
AX → mixeur natif, DVD → lecture dans l'ISO ou le RVZ, PAD, CARD. Le jeu
n'atteint jamais les registres matériels : un accès à `0xCC00xxxx` ou à
`0xCC008000` est une erreur qui donne le nom de la fonction fautive.

## Étape 4 : écran titre de MP4

Comparé image par image avec PartyBoard (même décomp).

## Étape 5 : REL

`bootDll`, puis un plateau et un mini-jeu.
