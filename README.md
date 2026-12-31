# dolnative

Fait tourner un jeu GameCube nativement sur PC, sans émulateur. Le code
PowerPC du jeu est traduit à l'avance en C, fonction par fonction, puis
compilé. Les bibliothèques de Nintendo (GX, DVD, PAD, CARD, OS, AR, VI) sont
remplacées par du code natif, le rendu passe par
[Aurora](https://github.com/encounter/aurora) et le son par MusyX en natif.

Ce dépôt ne contient rien d'un jeu. Chacun fournit sa propre image disque,
et la traduction se fait sur sa machine.

## Télécharger et jouer (Windows)

Rien à installer, aucune connaissance nécessaire :

1. Téléchargez `dolnative-windows.zip` dans la [dernière version](https://github.com/zeranemesis/dolnative/releases/latest).
2. Clic droit, « Extraire tout », puis ouvrez `dolnative.exe`.
3. Choisissez le dossier où sont vos images de disque GameCube (`.iso`, `.gcm`, `.gcz`, `.rvz`), puis un jeu.

La première fois, le jeu est traduit pour votre PC : souvent moins d'une minute sur un PC récent, quelques minutes ou plus
sur un petit. Ensuite il démarre tout de suite. dolnative ne fournit aucun jeu : il faut l'image d'un disque que vous possédez.
Le fichier `LISEZ-MOI.txt` du paquet explique le reste.

*English: download `dolnative-windows.zip` from the [latest release](https://github.com/zeranemesis/dolnative/releases/latest),
extract it, open `dolnative.exe`, choose the folder of your own GameCube disc images. Nothing else to install.*

## État des jeux

C'est une version d'essai. Aucun jeu n'a encore été joué du début à la fin, et les essais n'ont été faits que sur
quelques PC. « Parcouru » veut dire : les zones, circuits ou mini-jeux de la liste ont été chargés par téléportation et
regardés, surtout par des contrôles automatiques. Les défauts connus restants sont entre parenthèses.

- **Parcourus :** Mario Kart: Double Dash!!, Mario Party 4, 5, 6 et 7 (quelques décors de mini-jeux en 16:9),
  Mario Smash Football, Mario Power Tennis, Mario Golf: Toadstool Tour, WarioWare (pas les parties à plusieurs), Super
  Mario Sunshine (européen), Paper Mario : La Porte millénaire, Luigi's Mansion (côtés noirs de certaines pièces en 16:9),
  The Wind Waker, Twilight Princess, Four Swords Adventures (côtés noirs par endroits), Metroid Prime 1 et 2, Star Fox
  Adventures, Star Fox: Assault (fondus incomplets en 16:9, quelques zones lentes), F-Zero GX, Super Smash Bros. Melee
  (bandes sombres du titre en 16:9), Kirby Air Ride, Donkey Kong Jungle Beat, Wario World (menu un peu lent), Pokémon
  Colosseum, Nintendo Puzzle Collection, Sonic Adventure DX, Sonic Adventure 2 Battle, Sonic Heroes (affichage en 16:9),
  Sonic Riders, Sonic Mega Collection (son), Soulcalibur II, Viewtiful Joe 1, 2 et Red Hot Rumble, Spyro: A Hero's Tail,
  The Legend of Spyro: A New Beginning, Dragon Ball Z: Sagas, Crazy Taxi, Street Hoops, Street Racing Syndicate, Space
  Raiders, Ace Golf, Capcom vs. SNK 2 EO (menus et combat ; bords prolongés sur les menus en 16:9). Bomberman
  Generation (les cartes des six mondes, les combats de démonstration et les mini-jeux ; un combat à quatre joué en
  entier). Les éditions américaines de Mario Party 4 et 5 ont aussi été parcourues, et une partie normale y a été
  commencée depuis le menu (trois tours de plateau et trois mini-jeux chacune).
- **Joués sur leur début, pas encore parcourus en entier :** Pikmin 1 et 2 (plusieurs zones), Animal Crossing (jusqu'au
  village), Pokémon XD (jusqu'au premier combat ; petits défauts en 16:9), Billy Hatcher, Harry Potter, Astérix &
  Obélix XXL (deux arrêts d'une seconde), Chibi-Robo! (jusqu'au matin du deuxième jour,
  sauvegarde et reprise comprises), Call of Duty: Finest Hour (disque français, assaut de la première
  mission jusqu'au bombardement, sans avoir encore tiré ; image très sombre, que le jeu demande de compenser en
  réglant l'écran), Call of Duty 2: Big Red One (disque européen, les premières minutes de chacune des quatorze missions ;
  aucune jouée jusqu'au bout, ni l'enchaînement de l'une à l'autre).
- **Démarrent, pas encore parcourus en entier :** Baten Kaitos, Skies of Arcadia, Harvest Moon, Donkey Konga 1 à 3, Super
  Monkey Ball 1, 2 et Adventure, Mario Superstar Baseball, Crash Nitro Kart, SSX Tricky, 3 et On Tour, Spider-Man 1 et 2,
  Pac-Man World 2 et 3, Puyo Pop Fever, Bomberman Jetters et Land 2, Dragon Ball Z: Budokai 1 et 2,
  Sonic Gems Collection, et d'autres.
- **En partie :** The Legend of Zelda: Collector's Edition (les deux Zelda de la NES, l'essai de Wind Waker et les films ;
  pas Ocarina of Time ni Majora's Mask).
- **Ne marchent pas encore :** Super Mario Sunshine américain, Doshin the Giant.

Les éditions essayées sont surtout européennes. Une autre édition du même jeu peut ne pas démarrer.
Les jeux sur deux disques ne peuvent pas encore changer de disque pendant la partie.

## Construire depuis les sources

```powershell
git clone --recursive <ce dépôt>
python tools\dolnative.py "Mario Party 4.iso"
```

Au premier lancement, le jeu est traduit et compilé (quelques minutes, plus
le téléchargement des dépendances d'Aurora la toute première fois), puis
gardé dans `%LOCALAPPDATA%\dolnative\games\<id>-<empreinte>`. Les lancements
suivants réutilisent l’exécutable. `--rebuild` refait la traduction et la compilation.
Un jeu n'est compilé qu'une fois : ensuite, seuls les fichiers dont le code a changé le sont, et rien ne l'est quand une
nouvelle version de dolnative ne change pas ce jeu. Un disque à plusieurs programmes (Call of Duty 2 : un par mission) ne
prépare d'abord que le premier ; chaque autre l'est la première fois que le jeu y arrive. `--all-programs` les prépare tous
d'avance.
Pour une modification du moteur qui ne change pas la traduction, `--relink`
réutilise les sources C du cache et lance la compilation incrémentale. En
l’absence de traduction utilisable, le lanceur la génère. `--no-run` s’arrête
avant le démarrage du jeu.

**Sans décomp** (cas par défaut), les fonctions sont trouvées dans le DOL
(`tools/discover.py`), puis nommées à partir des jeux déjà traduits avec une
décomp, de la base de signatures de Dolphin (`Sys\totaldb.dsy`, si Dolphin
est installé), de leurs appels et de leur place (`port_symbols.py`,
`dsy_names.py`, `call_names.py`, `order_names.py`, `like_names.py`,
`os_names.py`).

**Avec la décomp du jeu** (decomp-toolkit), `--decomp <checkout>` donne les
noms et les limites exactes des fonctions. Sa version est choisie d'après
l'empreinte du `main.dol` (`config/*/build.sha1`). Si cette version n'a pas
encore de noms (`fn_XXXXXXXX`), ils sont repris d'une autre version de la
même décomp dont le DOL est dans `orig/<version>/sys`, à code identique.
Un jeu traduit avec sa décomp sert ensuite de référence de noms pour les
autres.

Les images RVZ, WIA et GCZ sont converties une fois en ISO
(`tools/rvz.py`, `tools/gcz.py`), dans `%LOCALAPPDATA%\dolnative\discs`. Avec
un Python d'avant la 3.14, qui ne sait pas lire Zstandard, il faut son module
`zstandard` ou le `DolphinTool.exe` de Dolphin (dans le PATH,
`Program Files\Dolphin*` ou la variable `DOLPHINTOOL`).

Il faut Windows, Python 3, LLVM (clang-cl), Visual Studio (SDK Windows),
CMake et Ninja. Toute édition de Visual Studio avec les outils C++ x64
convient, Build Tools et préversions comprises. clang-cl est cherché dans le
PATH, puis dans `Program Files\LLVM`, puis dans le LLVM livré avec Visual
Studio. Le code est compilé pour le processeur de la machine (AVX2 ou non).
Deux compilations lancées en même temps se suivent au lieu de se gêner.

Mesurer la fluidité, comparer deux versions et vérifier les zones d'un jeu :
voir [docs/MESURES.md](docs/MESURES.md).

## Le menu

`python tools\dolnative.py` sans disque compile puis ouvre le menu des jeux
(`menu/`). Au premier lancement il demande le dossier des jeux, puis prépare en
arrière-plan les shaders connus des jeux déjà lancés une fois. Le menu reconnaît les
bases distribuées dans `runtime/shaders` et les bases locales
`initial_pipeline_cache.db` de chaque jeu. Il reprend la compilation après
une mise à jour de la base ou de l’exécutable. F5 relance la détection.
`dolnative_menu.exe --list-shaders` liste les identifiants en attente.
Il liste les disques de ce dossier et de ceux ajoutés dans ses
réglages, avec la bannière et le titre lus sur le disque (une archive .zip
ou .7z ne les montre qu'après son premier lancement). Entrée lance le jeu :
la préparation s'affiche étape par étape, puis le menu se cache pendant la
partie et revient quand le jeu se ferme. Manette ou clavier : ↑↓ choisir,
Entrée/A jouer, R/Y réglages, Échap/B retour.

**Mods :** M (ou X) ouvre les mods du jeu choisi, ceux de
[GameBanana](https://gamebanana.com) : Entrée installe, active ou désactive,
Suppr retire. Sont pris en charge les fichiers du disque, ceux de ses archives
(`MRAM.arc/…`) et les packs de textures (`tex1_*`) ; pas ceux qui remplacent le
code du jeu fichier par fichier (`.dol`, `.rel`). Quand deux mods changent le
même fichier, le dernier installé ou réactivé l'emporte, et la liste le dit.
À droite de la liste, la fiche du mod choisi : image, auteur, version, taille,
place nécessaire et description (Page suivante ou RB pour la faire défiler).
Elle est gardée pour la prochaine fois, même sans connexion.

Un patch de disque entier (`.xdelta`, `.xdelta3`, `.vcdiff`) ou une archive
s'installe en le déposant sur la fenêtre, ou avec O (Select à la manette) dans
la page des mods. Un patch donne **un jeu à part** dans la liste, préparé comme
les autres, avec ses propres cartes mémoire, mods et compilation ; le disque
d'origine n'est jamais modifié. dolnative cherche seul ce disque à côté du
patch, à côté du jeu choisi et dans les dossiers du menu, et le reconnaît aux
sommes de contrôle du patch ; il faut l'image complète et non modifiée (`.iso`,
`.gcm`, `.gcz`, `.rvz`, ou une image NKit, dont l'original est reconstitué et
vérifié). Compter 0,8 à 1,5 Go par jeu patché (les parties vides du disque ne
prennent pas de place sur un disque NTFS) et une à deux minutes, puis la
préparation habituelle. Un mod qui charge son propre code pendant la partie
peut ne pas démarrer : le code est traduit à l'avance. En ligne de commande :
`python tools\mods.py install <disque> <patch ou archive>`.

**Espace disque :** E (ou RB sur la liste des jeux) montre la place libre et ce
que dolnative garde : jeux patchés, compilations, disques décompressés, mods,
moteur. Entrée, deux fois, efface ce qui peut être refait. Vos disques
d'origine, vos sauvegardes et vos cartes mémoire n'y sont jamais proposés, et un
fichier dont l'original ou le patch n'est pas retrouvé est gardé. La place
nécessaire est vérifiée avant chaque installation de mod ; ce qu'une
installation interrompue a laissé est effacé à la suivante. En ligne de
commande : `python tools\mods.py space`.

**Langues :** français, anglais, allemand, espagnol, italien et néerlandais,
pour le menu, le menu en jeu (F1) et les succès. Celle de Windows par défaut
(l'anglais si elle n'y est pas), sinon celle choisie dans les réglages ; en
ligne de commande, `DOLN_LANG` (`fr`, `en`, `de`, `es`, `it`, `nl`). La langue
des jeux eux-mêmes ne change pas. Tous les textes sont dans `runtime/texts.inc`.

Les améliorations sont toutes désactivées par défaut. Seuls les succès
RetroAchievements sont actifs, et rien n'est envoyé sans compte. Les réglages sont gardés
dans `%LOCALAPPDATA%\dolnative\menu.json` et passés au jeu par des variables
qu'il lit aussi lancé à la main :

| Réglage | Variable | Valeurs |
|---|---|---|
| Filtre d'image (pixels nets, bords lissés ou lignes d'une télé à tube) | `DOLN_FILTER` | pixels, smooth, tv |
| Console d'origine (640×480 en 4:3 avec son filtre, cadence, chargements et manettes comme sur GameCube ; passe avant les réglages d'image) | `DOLN_CONSOLE` | 0, 1 |
| Résolution du rendu | `DOLN_SCALE` | 1 (console 640×480) à 4, `window` |
| Format de l'image | `DOLN_ASPECT` | 4:3 (défaut), `wide-hud` (16:9 adaptatif : écran large, HUD aux bords, jamais étiré) |
| Côtés des scènes restées en 4:3 (en 16:9) | `DOLN_SIDES` | bords de l'image prolongés (défaut), `black` (bandes noires) |
| Anticrénelage | `DOLN_MSAA` | 1, 4 |
| Interface graphique essayée en premier | `DOLN_BACKEND` | d3d12 (défaut), d3d11, vulkan |
| Filtrage anisotrope | `DOLN_ANISOTROPY` | 1 à 16 |
| Plein écran | `DOLN_FULLSCREEN` | 0, 1 |
| Synchronisation verticale | `DOLN_VSYNC` | 0, 1 |
| Volume, en pour cent | `DOLN_VOLUME` | 0 à 100 par 10 (défaut 100) |
| Muet quand une autre fenêtre est devant | `DOLN_QUIET_AWAY` | 0, 1 |
| Jeux PAL en 60 Hz (si le jeu le propose : Sunshine passe à 30 i/s, même vitesse de jeu) | `DOLN_PAL60` | 0, 1 |
| Fréquence d'images : des images ajoutées entre celles du jeu, à la même vitesse. Éditions européennes de Mario Kart, Sunshine, Luigi's Mansion, The Wind Waker, Twilight Princess, Metroid Prime, Mario Party 5 à 7, et Mario Party 4 ; sans effet sur les autres. Un jeu à 25 i/s passe à 50 | `DOLN_TARGET_FPS` | 0 (console), 60, 120, 144, 240 |
| Résolution adaptée au PC : quand la carte graphique ne suit pas, l'image est dessinée un cran moins fine, le temps de la partie | `DOLN_FIT` | rien (automatique : petits PC seulement), 1 (toujours), 0 (jamais) |
| Compteur d'images par seconde | `DOLN_FPS` | 0, 1 |
| RetroAchievements (connexion en jeu par F1, seul le jeton de session est gardé) | `DOLN_RA` | 1 (défaut), 0 |
| Mode hardcore (le serveur peut le refuser : dolnative n'est pas un émulateur reconnu) | `DOLN_RA_HARDCORE` | 0, 1 |

**Petits PC :** au premier lancement, les réglages sont déjà les plus légers (résolution de la console, sans
anticrénelage ni filtrage). La « Configuration » Éco double la résolution. Un PC est tenu pour petit avec 4 fils
d'exécution ou moins, moins de 7 Go de mémoire, ou une puce graphique intégrée au processeur : la résolution choisie y
baisse d'un cran quand la puce ne suit plus, sans que le réglage gardé change, et remonte si cela n'a rien apporté.
Choisir soi-même une résolution pendant la partie arrête cet ajustement. Sans Direct3D 12, le jeu essaie Vulkan, puis
Direct3D 11. AVX2 n'est pas nécessaire.

En jeu, **F1** (ou **Select + Start** à la manette, **Z + Start** sur une manette
GameCube) met en pause et ouvre un menu par-dessus la dernière image :
reprendre, changer tout de suite la résolution, le format, le plein écran,
la fréquence d'images, le compteur d'images et le volume, voir les commandes, régler l'anticrénelage et l'anisotrope pour le
prochain lancement, ou quitter le jeu (retour au menu des jeux). Flèches ou
croix pour se déplacer, ←→ pour changer une valeur, Entrée/A pour valider,
F1, Échap ou B pour reprendre. Ces changements sont gardés dans `menu.json`.

La page **Codes** du même menu active des codes de triche Gecko ou Action Replay (déchiffrés) : « Coller un code copié »
prend celui du presse-papiers, et `%APPDATA%\dolnative\codes\<identifiant du jeu>.txt` garde ceux de chaque jeu, écrits
comme dans Dolphin, dont les listes sont lues aussi. Un code qui modifie le programme du jeu (Gecko `C2`, `04` vers des
instructions) ne marche pas : ce programme est traduit d'avance. **Redémarrer** relance le jeu avec les réglages choisis.

Clavier (port 1) : X = A, C = B, V = X, F = Y, Entrée = Start, Z = Z,
Q = L, E = R, flèches = stick, I/J/K/L = croix. Les manettes sont reconnues
par SDL.

### Cartes mémoire

Touche **C** (ou Select) dans le menu des jeux : les deux fentes côte à côte,
comme sur la GameCube, avec l'icône animée, la bannière, le commentaire et le
nombre de blocs de chaque sauvegarde. On y copie, déplace ou efface une
sauvegarde, et on formate une carte.

- **Importer** : des fichiers `.gci`, `.gcs`, `.sav` ou une carte entière
  (`.raw`, `.gcp`), par la touche R ou en les déposant sur la fenêtre, ou
  directement les sauvegardes de Dolphin (lues, jamais modifiées). Chaque
  sauvegarde va sur la carte de la région de son jeu ; rien n'est remplacé
  sans demander.
- **Exporter** : en `.gci`, une sauvegarde ou toute la carte.
- Les cartes sont dans `%APPDATA%\dolnative\MemoryCard<A|B>.<région>.raw`
  (format de Dolphin). La version d'avant chaque changement fait dans le menu
  reste à côté, en `.bak`.
- F-Zero GX et Phantasy Star Online lient leur sauvegarde au numéro de la
  carte : elles ne passent qu'en important la carte entière sur une carte vide.
- En ligne de commande : `dolnative_menu --saves` les liste,
  `dolnative_menu --import-saves FICHIERS…` les importe.

## Principes

Même ordre que ctrnative :

1. Les jeux doivent marcher.
2. **Aucune émulation.** Pas d'interpréteur de secours, pas de compteur de
   cycles, pas de microcode DSP. Une fonction du SDK qui touche le matériel
   est remplacée par une fonction native qui fait le même travail. Le flux
   GX que le jeu écrit lui-même (listes d'affichage, écritures directes dans
   le FIFO) part tel quel vers Aurora, qui tient le rôle du GPU. dolnative ne
   le lit que là où le jeu s'en sert pour piloter le GPU : commandes CP/XF
   reconnues à la traduction, tampons de registres BP que le GPU doit
   exécuter (Pokémon XD).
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
- `tools/discover.py` et `tools/*_names.py` : trouvent et nomment les
  fonctions d'un jeu sans décomp.
- `runtime/` : le runtime (OS, threads, DVD, VI, PAD, CARD, AR, GX vers
  Aurora, MusyX, THP, REL, succès) ; `runtime/games/` : ce qui est propre à
  une famille de jeux (Hudson, JSystem, HSD, Genius Sonority…) et les sauts
  de zone pour les essais ; `runtime/shaders/` : les shaders connus par jeu.
- `docs/PLAN.md` : le journal des étapes ; `docs/MESURES.md` : mesures et
  contrôles.
- `extern/aurora` : Aurora en sous-module, plus `patches/aurora.patch`
  (appliqué par CMake).
- `third_party/musyx` : MusyX avec son backend PC (voir `ORIGIN.md`).
- `tests/run_tests.ps1` : tests de sémantique des instructions et des
  outils ; `tests/zones/` : parcours des zones par jeu.
- `tools/game.ps1`, `tools/build.ps1` : boucle de développement.

Licence MIT (voir `LICENSE`). Aurora et MusyX ont leurs propres licences
MIT.

