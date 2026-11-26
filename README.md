# dolnative

Fait tourner un jeu GameCube nativement sur PC, sans émulateur. Le code
PowerPC du jeu est traduit à l'avance en C, fonction par fonction, puis
compilé. Les bibliothèques de Nintendo (GX, AX, DVD, PAD, CARD, OS) sont
remplacées par du code natif, et le rendu passe par
[Aurora](https://github.com/encounter/aurora).

Ce dépôt ne contient rien d'un jeu. Chacun fournit sa propre image disque,
et la traduction se fait sur sa machine.

**État : le code de Mario Party 4 (GMPE01 Rev 1, `main.dol`) est traduit et
se compile, mais ne tourne pas encore** (il manque le runtime). Voir
[docs/PLAN.md](docs/PLAN.md).

## Principes

Même ordre que ctrnative :

1. Les jeux doivent marcher.
2. **Aucune émulation.** Pas d'interpréteur de secours, pas de compteur de
   cycles, pas de lecture des commandes FIFO GX, pas de microcode DSP. Une
   fonction du SDK qui touche le matériel est remplacée par une fonction
   native qui fait le même travail.
3. Le jeu d'origine par défaut : même rythme, même résolution, même logique.
4. Les améliorations (résolution, écran large, mods) uniquement en options,
   désactivées par défaut.

Un jeu décompilé (par exemple la décomp de Mario Party 4) se branche
par-dessus, fonction par fonction, à la place du code traduit.

## Outils

- `tools/symbols_to_map.py` : convertit le `symbols.txt` d'une décomp
  (decomp-toolkit) en liste « adresse taille nom » des fonctions.
- `tools/recomp.py` : traduit un DOL en C, une fonction C par fonction du jeu.
  Écrit aussi `report.txt`, la liste des fonctions à remplacer en natif.
- `tools/build.ps1` : compile ce C avec clang-cl en `game.dll`.
- `tests/run_tests.ps1` : tests de sémantique des instructions.

Il faut Python 3, LLVM (clang-cl), Visual Studio (pour le SDK Windows),
CMake et Ninja.
