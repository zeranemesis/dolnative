# dolnative

Fait tourner un jeu GameCube nativement sur PC, sans émulateur. Le code
PowerPC du jeu est traduit à l'avance en C, fonction par fonction, puis
compilé. Les bibliothèques de Nintendo (GX, DVD, PAD, CARD, OS, AR, VI) sont
remplacées par du code natif, le rendu passe par
[Aurora](https://github.com/encounter/aurora) et le son par MusyX en natif.

Ce dépôt ne contient rien d'un jeu. Chacun fournit sa propre image disque,
et la traduction se fait sur sa machine.

**État (Windows) :** huit jeux se jouent : Super Smash Bros. Melee (GALE01
Rev 2), Mario Kart: Double Dash!! (GM4P01), Super Mario Sunshine (GMSP01),
Twilight Princess (GZ2P01) et Mario Party 4 (GMPE01 Rev 1), 5 (GP5P01),
6 (GP6P01) et 7 (GP7P01). The Wind Waker (GZLP01) fige pour l'instant au
démarrage. Aucune partie complète n'a encore été jouée. Voir
[docs/PLAN.md](docs/PLAN.md).

## Lancer un jeu

```powershell
git clone --recursive <ce dépôt>
python tools\dolnative.py "Mario Party 4.iso" --decomp <checkout de la décomp>
```

Au premier lancement, le jeu est traduit et compilé (environ 4 min, plus le
téléchargement des dépendances d'Aurora la toute première fois), puis
gardé dans `%LOCALAPPDATA%\dolnative\games\<id>-<empreinte>`. Les lancements
suivants sont immédiats. `--rebuild` refait tout, `--no-run` s'arrête avant de
lancer.

Il faut aujourd'hui la décomp du jeu (decomp-toolkit) pour les noms et les
limites des fonctions. Sa version est choisie d'après l'empreinte du
`main.dol` (`config/*/build.sha1`). Si cette version n'a pas encore de noms
(`fn_XXXXXXXX`), ils sont repris d'une autre version de la même décomp dont le
DOL est dans `orig/<version>/sys` (`tools/port_symbols.py`), à code identique.

Les images RVZ, WIA et GCZ sont converties une fois en ISO par le
`DolphinTool.exe` de Dolphin (dans le PATH, `Program Files\Dolphin*` ou la
variable `DOLPHINTOOL`), dans `%LOCALAPPDATA%\dolnative\discs`.

### Le menu

`python tools\dolnative.py` sans disque compile puis ouvre le menu des jeux
(`menu/`). Au premier lancement il demande le dossier des jeux, puis prépare en
arrière-plan ceux dont les shaders sont connus (`runtime/shaders`) et les compile.
Il liste les disques de ce dossier et de ceux ajoutés dans ses
réglages, avec la bannière et le titre lus sur le disque (une archive .zip
ou .7z ne les montre qu'après son premier lancement). Entrée lance le jeu :
la préparation s'affiche étape par étape, puis le menu se cache pendant la
partie et revient quand le jeu se ferme. Manette ou clavier : ↑↓ choisir,
Entrée/A jouer, R/Y réglages, Échap/B retour.

**Mods :** M (ou X) ouvre les mods du jeu choisi, ceux de
[GameBanana](https://gamebanana.com) : Entrée installe, active ou désactive,
Suppr retire. Sont pris en charge les fichiers du disque, ceux de ses archives
(`MRAM.arc/…`) et les packs de textures (`tex1_*`) ; pas ceux qui changent le
code du jeu (`.xdelta`, `.dol`, `.rel`). Un mod qui n'est pas sur GameBanana
s'installe avec `python tools\mods.py install <disque> <archive>`.

Les réglages d'amélioration sont tous désactivés par défaut. Ils sont gardés
dans `%LOCALAPPDATA%\dolnative\menu.json` et passés au jeu par des variables
qu'il lit aussi lancé à la main :

| Réglage | Variable | Valeurs |
|---|---|---|
| Résolution du rendu | `DOLN_SCALE` | 1 (console 640×480) à 4, `window` |
| Format de l'image | `DOLN_ASPECT` | 4:3 (défaut), `wide-hud` (16:9 adaptatif : écran large, HUD aux bords, jamais étiré) |
| Anticrénelage | `DOLN_MSAA` | 1, 2, 4, 8 |
| Filtrage anisotrope | `DOLN_ANISOTROPY` | 1 à 16 |
| Plein écran | `DOLN_FULLSCREEN` | 0, 1 |
| Synchronisation verticale | `DOLN_VSYNC` | 0, 1 |
| Jeux PAL en 60 Hz (si le jeu le propose : Sunshine passe à 30 i/s, même vitesse de jeu) | `DOLN_PAL60` | 0, 1 |
| Images par seconde | `DOLN_FPS` | 0, 1 |

En jeu, **F1** met en pause et ouvre un menu par-dessus la dernière image :
reprendre, changer tout de suite la résolution, le format, le plein écran
et le compteur d'images, régler l'anticrénelage et l'anisotrope pour le
prochain lancement, ou quitter le jeu (retour au menu des jeux). Flèches ou
croix pour se déplacer, ←→ pour changer une valeur, Entrée/A pour valider,
F1 ou Échap pour reprendre. Ces changements sont gardés dans `menu.json`.

Clavier (port 1) : X = A, C = B, V = X, F = Y, Entrée = Start, Z = Z,
Q = L, E = R, flèches = stick, I/J/K/L = croix. Les manettes sont reconnues
par SDL. Carte mémoire : `%APPDATA%\dolnative\MemoryCardA.<région>.raw`
(format Dolphin).

Il faut Windows, Python 3, LLVM (clang-cl), Visual Studio (SDK Windows),
CMake et Ninja.

## Principes

Même ordre que ctrnative :

1. Les jeux doivent marcher.
2. **Aucune émulation.** Pas d'interpréteur de secours, pas de compteur de
   cycles, pas de lecture des commandes FIFO GX de notre côté, pas de
   microcode DSP. Une fonction du SDK qui touche le matériel est remplacée
   par une fonction native qui fait le même travail.
3. Le jeu d'origine par défaut : même rythme, même résolution, même logique.
4. Les améliorations (résolution, écran large, mods) uniquement en options,
   désactivées par défaut.

Un jeu décompilé se branche par-dessus, fonction par fonction, à la place du
code traduit.

## Contenu

- `tools/dolnative.py` : le lanceur (ISO → traduction → compilation → cache).
- `menu/` : le menu des jeux et des réglages (SDL3, projet CMake à part).
- `tools/recomp.py` : traduit le DOL et les REL en C. Écrit aussi
  `report.txt`, la liste des fonctions qui touchent encore au matériel.
- `runtime/` : le runtime (OS, threads, DVD, VI, PAD, CARD, AR, GX vers
  Aurora, MusyX, REL) ; `runtime/games/` : ce qui est propre à une famille
  de jeux (moteur Hudson).
- `extern/aurora` : Aurora en sous-module, plus `patches/aurora.patch`
  (appliqué par CMake).
- `third_party/musyx` : MusyX avec son backend PC (voir `ORIGIN.md`).
- `tests/run_tests.ps1` : tests de sémantique des instructions.
- `tools/game.ps1`, `tools/build.ps1` : boucle de développement.

Licence MIT (voir `LICENSE`). Aurora et MusyX ont leurs propres licences
MIT.
