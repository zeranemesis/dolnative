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

Suite du 2026-11-26 :

- **GX → Aurora** (l'Aurora de Marioparty4 et sa build MSVC, liées
  telles quelles) :
  - `tools/gen_gx_bridge.py` génère 137 ponts pour les fonctions à
    arguments scalaires (arguments sur la pile compris), et seulement pour
    celles qu'Aurora implémente ;
  - `runtime/gx_bridge.c` contient les ponts écrits à la main : objets
    texture et palette doublés côté hôte (une étiquette dans l'objet du jeu
    les retrouve, même après une copie), matrices converties, listes
    d'affichage et tableaux passés tels quels (format de la console) ;
  - les écritures du jeu dans `0xCC008000` vont dans le tampon de commandes
    d'Aurora par `GXCmd1u*`, comme ses propres fonctions `GXPosition*` ;
  - fenêtre ouverte au démarrage, image présentée au retrace qui suit
    `GXCopyDisp`.
- **Threads** (`natives_thread.c`) : une fibre par thread du jeu, un seul
  thread hôte, règles de priorité du SDK. Les files de messages, mutex et
  conditions restent traduits.
- **setjmp/longjmp du jeu** (`longjmp.c` + `games/hudson_jmp.c`) : le
  traducteur pose un `setjmp` de l'hôte à chaque appel de `gcsetjmp`
  (`--setjmp`), donc `gclongjmp` revient dans le bon cadre C. Un tampon
  réécrit par le jeu (nouveau processus) démarre une fibre.
- **ARAM** (`natives_ar.c`) : tampon de 16 Mo côté hôte, DMA par memcpy,
  file ARQ.
- `sc` est traduit en instruction vide : l'appel système du SDK ne fait que
  synchroniser le pipeline.

Provisoire, marqué `shortcut:` : son coupé (`games/hudson_msm_silent.c`,
`natives_dsp_silent.c`). La vraie solution est MusyX en natif, qui mixe en
logiciel ce que la console mixait sur son DSP.

MP4 passe maintenant `HuSysInit`, `HuPrcInit`, `HuPadInit`, `Hu3DInit`,
etc., puis s'arrête dans `omDLLLink`. Il charge `bootDll.rel` et appelle son
code (0x8040F278), qui n'est pas traduit : c'est l'étape 5. Aucune image
n'a encore été dessinée, donc les ponts GX ne sont pas encore vérifiés.

Reste aussi : CARD, entrées clavier et manette, taille exacte des tableaux
de sommets (pour l'instant 65 536 × pas).

Mémoire, threads de l'OS (`OSCreateThread`… sur de vrais threads ou des
fibres), et remplacement des fonctions du SDK par leur nom : GX → Aurora,
AX → mixeur natif, DVD → lecture dans l'ISO ou le RVZ, PAD, CARD. Le jeu
n'atteint jamais les registres matériels : un accès à `0xCC00xxxx` ou à
`0xCC008000` est une erreur qui donne le nom de la fonction fautive.

## Étape 4 : écran titre de MP4

Comparé image par image avec PartyBoard (même décomp).

## Étape 5 : REL (en cours)

Fait le 2026-11-26 :

- `tools/recomp.py --iso --config` traduit tous les REL listés dans le
  `config.yml` de la décomp : les fichiers sont lus dans l'ISO via le FST
  (`tools/disc.py`), les symboles et le découpage viennent de la décomp.
  Pour MP4 : 98 REL, 11 012 fonctions avec le DOL ; seules 2 fonctions du
  débogueur sont intraduisibles. Compilation complète en ~90 s.
- Chaque REL est traduit à une adresse virtuelle (0x90000000 + n° × 8 Mo).
  Le numéro vient de l'ordre dans la configuration, car les id de module
  ne sont pas uniques : presque tous les REL de MP4 ont l'id 1.
- Relocations `ADDR16_*` vers le DOL : résolues à la traduction. Vers le
  REL lui-même : `RB(module, section) + décalage`, calculé à l'exécution.
  Une relocation `ADDR16` pointe sur l'immédiat, soit l'instruction + 2.
  `REL24` : appel direct à la fonction traduite. Les tables de `switch`
  d'un REL sont lues dans ses relocations de données ; le `switch` porte
  sur `ctr - base de la section`.
- `runtime/rel.c` : `OSLink` natif. Il appelle l'original traduit (qui ne
  fait que corriger la mémoire), puis reconnaît le module (id, taille du
  code, taille du bss) et note où ses sections ont été chargées.
  `ppc_call_indirect` ramène une adresse d'un REL à sa fonction traduite.
- Arène : la réserve native ne prend plus que 64 Ko en haut de la mémoire
  (`OSAlloc` de MP4 échouait avec 1 Mo pris).
- ARQ/AR : callbacks lancés à la fin de la copie (MP4 attend dans
  `while (HuARDMACheck());`, qu'aucune interruption ne peut couper).
- Cache verrouillé : `LCStoreBlocks`/`LCLoadBlocks` natifs (copies).
- Diagnostics : nom du dernier natif appelé, pile de l'hôte sur `abort()`
  (adresses à passer à `llvm-symbolizer`), journal d'Aurora sur la sortie
  d'erreur, `DOLN_TRACE_DVD`, `DOLN_TRACE_JMP`.

**Résultat : MP4 affiche le logo Nintendo puis le logo Hudson**, rendus par
le code traduit à travers Aurora.

Vers 20 s, Aurora s'arrête (`abort` dans `gfx::push`) : son tampon d'image
déborde. Le raccourci de `GXSetArray` (taille = 65 536 × pas) lui fait
copier des tableaux énormes à chaque dessin. La mémoire monte aussi de
~125 Mo/s jusqu'à 1,7 Go. Il faut la vraie taille des tableaux, et deux
options ne lisent pas les commandes GX de notre côté :

1. modifier Aurora pour qu'elle déduise la taille de l'indice maximal
   qu'elle lit déjà en décodant chaque dessin ;
2. lire les listes d'affichage pour trouver cet indice, ce qui revient à
   lire les commandes GX : contraire à la règle « zéro émulation ».

Suite du 2026-11-26 :

- **Aurora modifiée** (choix de l'utilisateur), patch dans
  `patches/aurora-array-size-from-draws.patch`, appliqué à
  `Marioparty4\extern\aurora` mais non commité. Un `GXSetArray` de taille 0
  dit « taille inconnue », et `draw_prim` agrandit alors le tableau jusqu'à
  l'indice maximal du dessin, avant la décision de fusion. Une taille
  donnée (PartyBoard) garde l'ancien comportement.
- **Textures** : Aurora donne un nouvel identifiant à chaque
  `GXInitTexObj` et met en cache par identifiant, alors que MP4 réinitialise
  ses objets texture avant chaque dessin : une texture GPU par dessin,
  jamais libérée (+1 Go/s). `gx_bridge.c` reprend l'identifiant d'une image
  déjà vue (même adresse, taille, format et octets) et libère l'ancienne
  quand les octets changent (`GXDestroyTexObj`). Même chose pour les
  palettes. Décalages des champs d'Aurora codés en dur (`TEXOBJ_ID`...) :
  à revoir si Aurora change.
- `CMakeLists.txt` lit les bibliothèques de `partyboard.exe` dans le
  `build.ninja` de la build Aurora et copie ses DLL.

**Résultat : l'écran titre de MP4 s'affiche, avec les personnages 3D
animés.** Mémoire stable à 490 Mo, 3 000 images présentées en 60 s, sans
plantage. Son coupé, aucune entrée : on ne peut pas encore passer « PRESS
START ».

Entrées (2026-11-26) : `PADRead` passe par celui d'Aurora (manettes SDL et
clavier), converti au format big-endian du jeu. Sans disposition
enregistrée, le port 1 reçoit celle-ci : X = A, C = B, V = X, F = Y,
Entrée = Start, Z = Z, Q = L, E = R, flèches = stick, I/J/K/L = croix.
`DOLN_PRESS="start@1300,a@1700"` appuie sur un bouton pendant 10 retraces à
partir d'un numéro de retrace (pour les essais sans personne au clavier).

Carte mémoire : « aucune carte » pour l'instant (`natives_card.c`, marqué
`shortcut:`). MP4 passe l'écran titre, charge `modeseldll`, puis affiche
« SELECT A FILE » / « No valid Memory Card » et propose de continuer sans
sauvegarder.

Son (2026-11-26) : MusyX en natif.

- MusyX vient de la décompilation d'AxioDL avec le backend PC de PartyBoard
  (`hw_pc.c`, qui mixe en logiciel vers SDL), compilé depuis
  `Marioparty4\extern\musyx`. Les accroches de diagnostic de PartyBoard
  sont vides (`runtime/musyx_host.c`).
- La bibliothèque msm du jeu reste traduite et appelle l'API MusyX, que
  `runtime/musyx.c` relaie :
  - groupes : la conversion sur place est sans risque, parce que msm relit
    les données sur le disque avant chaque `sndPushGroup` ;
  - morceaux : convertis sur une copie (code de PartyBoard) ;
  - paramètres : convertis à chaque appel.
- Flux : MusyX appelle le rappel du jeu (`msmStreamUpdateFunc`) depuis son
  fil audio. Un verrou de code invité garantit qu'un seul fil exécute du
  code du jeu. Le fil du jeu le relâche pendant les attentes et pendant
  chaque appel à MusyX, comme une interruption de la console. Le rappel
  tourne sur un contexte d'interruption avec sa propre pile invitée.
- `DOLN_TRACE_SND` trace msm et MusyX ; `PARTYBOARD_AUDIO_DUMP=fichier`
  enregistre la sortie (PCM 16 bits stéréo, 32 kHz).

Résultat : musique de l'écran titre (flux), musique du menu (séquence) et
effets sonores produits. Ce n'est vérifié que par l'enregistrement : je
n'ai rien écouté moi-même.

Ajouts du 2026-11-26 :

- **Effets d'ambiance** (réverbération STD/HI, chorus, écho) : les réglages
  sont lus dans la structure du jeu, aux décalages de la console
  (0x13C/0x1C4/0x90/0x3C après la zone de travail). Les rappels du jeu, qui
  sont ceux de MusyX, sont remplacés par leurs versions natives.
- **Son 3D** : émetteurs et auditeurs doublés côté hôte.
- **Son THP** : `HuTHPPCM16Mix` (appelé par `hw_pc.c` toutes les 5 ms)
  exécute le rappel AI du jeu sur le contexte d'interruption, puis ajoute
  son tampon à la sortie de MusyX. `PPC_NOP_FUNC` remplace le rappel AI de
  MusyX attendu par le lecteur THP.
- **Attente du retrace** : c'est une vraie attente de thread
  (`thread_sleep_until`), donc les threads de priorité plus basse tournent
  pendant ce temps, comme sur la console. Le décodeur THP est l'un d'eux.
- **Carte mémoire** : la carte d'Aurora en image brute
  (`%APPDATA%\dolnative\MemoryCardA.USA.raw`, même format que Dolphin).
  `CARDFileInfo` est doublé, `CARDStat` converti, et « fichier absent » est
  rétabli (le dossier GCI d'Aurora répondait « pas de carte » et perdait le
  fichier juste après sa création). MP4 crée et écrit sa sauvegarde, puis
  entre dans la scène d'introduction de l'histoire.

- **Vidéos THP**, réglées par trois corrections :
  - les registres spéciaux du processeur (HID2, WPAR, DMA…) sont communs à
    tous les threads (`ppc_sprs`). Le décodeur, dans un autre thread, ne
    voyait pas le cache verrouillé activé par `LCEnable` ;
  - le retrace est une horloge unique : chaque trame est traitée une seule
    fois (compteur, callbacks, présentation), même si plusieurs threads
    l'attendent. Le décodeur THP l'attend aussi ;
  - le rappel AI du jeu tourne dès qu'il est enregistré : le lecteur THP ne
    lance pas le DMA audio quand MusyX est là, et cale ses images sur le
    son.

  La vidéo d'ouverture se lit entièrement, avec son.

Pas encore :
- **`dsp_coef.bin`** (ROM de la console) : rééchantillonnage linéaire à la
  place ;
- **les flux libérés** gardent leur emplacement.

Reste : un plateau et un mini-jeu ; liens entre REL (aucun dans MP4).

## Autonomie (fait le 2026-11-26)

- **Aurora** : sous-module `extern/aurora` (encounter/aurora, commit
  5143394), plus `patches/aurora.patch`, que CMake applique s'il ne l'est
  pas encore. Le patch contient la taille des tableaux déduite des indices,
  ainsi que les modifications de PartyBoard sur `pad.cpp` (clavier),
  `gpu.cpp` et `window.cpp`. Elle est construite avec clang-cl (CMake
  refuse de mélanger clang-cl et MSVC) ; ses dépendances sont téléchargées
  par CMake à la première configuration.
- **MusyX** : copié dans `third_party/musyx`, avec le backend PC de
  PartyBoard, qui n'existait que dans un checkout local (voir `ORIGIN.md`).
- **Le lanceur** `tools/dolnative.py` prend l'ISO et la décomp, choisit la
  version de la décomp d'après le SHA-1 du DOL, traduit, compile avec
  l'environnement de Visual Studio et range le résultat dans
  `%LOCALAPPDATA%\dolnative\games\<id>-<sha>`. Aurora et MusyX sont
  compilés une seule fois, dans `%LOCALAPPDATA%\dolnative\build`, pour
  tous les jeux. MP4 : 4 min 22 s au premier lancement.
- Plus aucune dépendance au dossier Marioparty4.

Prochaines étapes de l'autonomie :
- **lire les RVZ** : les jeux de `C:\GC` sont dans ce format ;
- **un jeu sans décomp** : trouver les fonctions sans `symbols.txt`
  (signatures du SDK, analyse des appels).

Le jeu charge les REL à une adresse qu'il choisit à l'exécution (tas), et
`OSLink` corrige alors les instructions (`lis`/`addi`, relocations
`ADDR16_HA`/`LO`) et les données. Le code traduit ne peut donc pas garder
les constantes du fichier. Il faut :

- traduire chaque REL avec ses relocations : une constante corrigée devient
  « base de la section à l'exécution + décalage » ;
- un `OSLink` natif qui enregistre la base du module pour
  `ppc_call_indirect` ;
- `_kerent` (table de sauts que les REL de MP4 importent) : ses cibles
  tombent hors des fonctions connues (rapport de l'étape 2), à comprendre.

## Deuxième jeu : Mario Party 6 PAL (2026-11-26)

Testé depuis `C:\GC\Mario Party 6 (Europe).rvz` avec la décomp `C:\marioparty6`
(config GP6P01). Ce qu'il a fallu ajouter, rien de propre à MP6 :

- RVZ/WIA/GCZ : conversion en ISO par DolphinTool (lanceur).
- Noms : les symboles PAL sont presque tous `fn_`, donc les natifs ne se
  branchaient pas. `tools/port_symbols.py` reprend les noms de GP6E01 par code
  identique (adresses masquées), puis par distance au voisin déjà reconnu pour
  les petites fonctions en double : 5 478 noms sur 5 914.
- REL : chemins `orig/<version>/files/...` et noms de fichiers sans casse.
- Tables de `switch` non nommées : repérées dans le code
  (`lis/addi … lwzx; mtctr; bctr`, nombre de cas pris du `cmplwi`). Toutes
  les tables du DOL de MP6 sont trouvées ; sur MP4, toutes sauf 2 des tables
  nommées (qui restent lues depuis symbols.txt).
- PAL : mode vidéo d'après la région du disque (0x800000CC), retrace à 50 Hz
  pour VI_PAL, 59,94 Hz sinon (suivi de VIConfigure) ; carte mémoire
  `MemoryCardA.EUR.raw`.

Résultat : avertissement santé, logo Dolby, écran titre et livre du choix
de fichier en 3D, sans plantage. Les 50 « sauts au milieu d'une fonction »
restants sont des données prises pour du code (sauts vers .data/.sbss).
Son pas vérifié, aucun plateau ni mini-jeu joué.
