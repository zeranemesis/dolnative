# dolnative

Fait tourner un jeu GameCube nativement sur PC, sans émulateur. Le code
PowerPC du jeu est traduit à l'avance en C, fonction par fonction, puis
compilé. Les bibliothèques de Nintendo (GX, DVD, PAD, CARD, OS, AR, VI) sont
remplacées par du code natif, le rendu passe par
[Aurora](https://github.com/encounter/aurora) et le son par MusyX en natif.

Ce dépôt ne contient rien d'un jeu. Chacun fournit sa propre image disque,
et la traduction se fait sur sa machine.

**État : Mario Party 4 (GMPE01 Rev 1) tourne sur Windows.** Il passe la
vidéo d'ouverture, l'écran titre et les menus, sauvegarde sur la carte
mémoire et entre dans l'histoire, avec image et son. Aucune partie complète
n'a encore été jouée. **Mario Party 6 (GP6P01, PAL)** arrive à l'écran titre et
au choix de fichier. Voir [docs/PLAN.md](docs/PLAN.md).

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
