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
suivants réutilisent l’exécutable. `--rebuild` refait la traduction et la compilation.
Pour une modification du moteur qui ne change pas la traduction, `--relink`
réutilise les sources C du cache et lance la compilation incrémentale. En
l’absence de traduction utilisable, le lanceur la génère. `--no-run` s’arrête
avant le démarrage du jeu.

Il faut aujourd'hui la décomp du jeu (decomp-toolkit) pour les noms et les
limites des fonctions. Sa version est choisie d'après l'empreinte du
`main.dol` (`config/*/build.sha1`). Si cette version n'a pas encore de noms
(`fn_XXXXXXXX`), ils sont repris d'une autre version de la même décomp dont le
DOL est dans `orig/<version>/sys` (`tools/port_symbols.py`), à code identique.

Les images RVZ, WIA et GCZ sont converties une fois en ISO par le
`DolphinTool.exe` de Dolphin (dans le PATH, `Program Files\Dolphin*` ou la
variable `DOLPHINTOOL`), dans `%LOCALAPPDATA%\dolnative\discs`.

### Mesurer la fluidité native

Depuis PowerShell, choisir un nouveau dossier pour chaque essai et quitter le jeu
normalement pour finaliser le rapport.

```powershell
python tools\dolnative.py "jeu.iso" --benchmark mesures-01
python tools\benchmark.py mesures-01\frames.csv --start 30 --duration 60
```

La première commande lance l’exécutable natif et produit `frames.csv`,
`runtime.log`, `summary.json` et, pour MusyX, `audio.log`. Les anciens
exécutables demandent une fois `--relink`. Les statistiques mesurent les
intervalles entre présentations du moteur. Le P99 est le délai sous lequel
passent 99 % des intervalles. La colonne `over_1_5x_median` compte les
intervalles dépassant 1,5 fois la médiane. Pour comparer deux essais, garder
les mêmes options vidéo, le même passage et le même état du cache. Les
chargements, captures d’écran et changements de cadence des cinématiques
peuvent déplacer les pics. Ces mesures ne déterminent pas la latence manette-écran.

### Contrôler chaque image

Sur une séquence de jeu PAL à 50 images/s, le budget nominal est de 20 ms.
Pour détecter toute image qui dépasse 25 ms sur une fenêtre de 18 secondes,
utiliser par exemple la commande suivante.

    python tools/benchmark.py mesures-01/frames.csv --start 42 --duration 18 --max-gap-ms 25

Le seuil est un choix de test, à adapter à la cadence de chaque scène. La
commande échoue dès qu’au moins un intervalle dépasse le seuil, y compris
s’il chevauche le début ou la fin de la fenêtre. Une fenêtre tronquée est
invalide. Dans `compare_runs.py`, le même paramètre contrôle tous les essais
candidats, même si les moyennes sont meilleures. `over_limit` indique le
nombre de dépassements du pire essai. Les horodatages du moteur ne mesurent
pas directement la cadence de rafraîchissement du moniteur.

Pour réduire la concurrence avec les tâches de fond, le lanceur Windows
démarre les jeux en priorité supérieure à la normale.
`$env:DOLN_GAME_PRIORITY = "normal"` rétablit le réglage habituel.
`"above_normal"` réactive cette priorité pour toute la bibliothèque. Ce réglage ne change
pas les priorités des compilateurs, du menu ou des autres applications.

Lors de la préparation avec `--shaders`, le lanceur conserve aussi les
descriptions de pipelines déjà rencontrées sur ce PC pour le même jeu.
Elles servent à reconstruire le cache graphique après une mise à jour
du pilote. Les profils isolés (`DOLN_USER_DIR`) sont exclus de cette fusion.

`--wait-shaders` attend les pipelines graphiques connus avant de démarrer le
jeu avec Direct3D ou Vulkan. La barre de titre indique la progression.
Pour les lancements ordinaires, le lanceur active cette attente une fois
la préparation des shaders terminée pour la version installée de chaque jeu.
`$env:DOLN_WAIT_SHADERS = "0"` conserve la compilation en arrière-plan.
Les essais chronométrés attendent uniquement sur demande.
Après 15 secondes sans progression ou 180 secondes au total, la compilation
continue en arrière-plan. Les shaders inconnus peuvent toujours nécessiter
une compilation pendant la partie. `--reuse-shaders` copie les bases de
données graphiques locales dans le profil isolé d’un essai chronométré.
Les deux options sont indépendantes.

Sur les moteurs graphiques qui compilent dans un thread séparé, un dessin
qui dépend d’un pipeline encore en compilation attend sa disponibilité
pendant cinq secondes au maximum. Cette attente peut causer un ralentissement
à la première apparition d’un effet. Elle reste active lorsque la préparation
au démarrage est désactivée. Si le délai expire, le moteur journalise
l’échec et le dessin peut manquer sur cette image.
Pour repérer les effets concernés, définir
`$env:DOLN_TRACE_PIPELINES = "1"` avant de lancer le jeu. Retirer cette
variable pour les mesures de performance courantes.

    python tools/dolnative.py jeu.iso --benchmark essai-cache --benchmark-seconds 90 --reuse-shaders --wait-shaders

### Comparer deux versions

```powershell
python tools/dolnative.py jeu.iso --benchmark essai-A --benchmark-seconds 90
# Installer la seconde version avec les mêmes paramètres vidéo.
python tools/dolnative.py jeu.iso --benchmark essai-B --benchmark-seconds 90
python tools/benchmark.py essai-B/frames.csv --baseline essai-A/frames.csv --start 20 --duration 60 --tolerance 5
```

Le délai inclut le démarrage, sauf avec `--wait-shaders` où il commence
à la détection du fichier de mesures de la première image (après au plus
210 secondes d’attente). À l’échéance, le lanceur demande la fermeture
normale de la fenêtre. Chaque essai chronométré utilise un dossier utilisateur
neuf dans le dossier du rapport, avec les succès en ligne désactivés.

Le code de sortie 1 signale une baisse de cadence moyenne, du 1 % low ou du
0,1 % low, ou une hausse du P95 ou P99 supérieure à la tolérance en pourcentage.
Les deux « low » donnent la cadence calculée sur la durée moyenne des 1 % et
0,1 % d’images les plus lentes. Répéter les essais dans les deux ordres.

Le rapport inclut le temps CPU cumulé du processus, son pic de mémoire
résidente et les alertes audio disponibles. Sous Windows, les compteurs GPU
disponibles sont échantillonnés environ chaque seconde. Le pourcentage indique
la moyenne du moteur GPU le plus occupé à chaque relevé pour ce processus.
La mémoire dédiée et la mémoire partagée sont séparées. Un champ absent signale
une mesure indisponible. Le taux GPU ne mesure pas la durée de rendu d’une image.

Pour comparer une bibliothèque entière, placer les dossiers des essais sous
deux répertoires et exécuter la commande suivante.

    python tools/compare_runs.py avant apres --start 20 --duration 60

Chaque groupe correspond à un identifiant de disque et une empreinte DOL.
Utiliser une seule scène par groupe. L’outil compare les médianes vidéo et
le pire nombre d’alertes ou d’erreurs audio, et signale les jeux manquants.
Pour les exécutables récents, les champs pad_to_submit indiquent le temps
entre la fin de la dernière lecture de manette et la remise de l’image au
moteur. Ils excluent les images sans nouvelle lecture et ne prouvent pas
que l’action est déjà visible à l’écran.

La recherche inversée des écritures de textures peut être testée dans une
compilation séparée avec `-DDOLN_FAST_FLUSH=ON`. Elle reste désactivée par
défaut car son effet sur les temps d’image varie selon les scènes. Le compteur
`audio_empty_after_slow_mix` signale une file SDL passée de non vide à vide
pendant un traitement audio de 5 ms ou plus. Il ne prouve pas une coupure audible.

Le tableau `longest_intervals` de chaque rapport individuel localise les
cinq intervalles les plus longs dans la fenêtre choisie. `end_s` est le
temps écoulé depuis la première présentation, `gap_ms` la durée de
l’intervalle et `retrace_delta` le nombre de retracements vidéo écoulés.
`pad_to_submit_ms` vaut `null` si aucune nouvelle lecture n’est disponible.
Un intervalle long n’indique pas à lui seul quel composant l’a causé.

### Réveil du moteur pendant les attentes

Le mode normal vérifie le travail en attente au plus tard toutes les 4 ms
lorsque les threads du jeu sont bloqués. Pour tester le réveil sélectif,
définir `$env:DOLN_IDLE_EVENT = "1"` dans la session PowerShell avant un
essai avec `--benchmark`. Revenir au témoin avec `$env:DOLN_IDLE_EVENT = "0"`.
Les deux modes utilisent le même exécutable après recompilation du moteur.

Le mode expérimental attend la prochaine échéance connue, au plus 20 ms.
Le passage d’un thread à l’état prêt, un rappel différé ou une nouvelle
alarme peuvent interrompre cette attente. Une attente sans échéance ou avec
des rappels déjà en file conserve le plafond de 4 ms. Les boucles actives
gardent leur limite de 1 ms. Les fréquences du jeu restent inchangées.

Dans `summary.json`, `idle_sleeps` compte les attentes sur minuterie et
`idle_signals` celles interrompues par un signal. `idle_failures` compte les
échecs de programmation ou d’attente de la minuterie. `idle_sleeps_per_period`
est la moyenne par période de diagnostic, d’environ une seconde. Ces nombres
ne mesurent ni les changements de contexte Windows ni le temps CPU. Comparer
des séquences de même longueur avec les mêmes commandes.

### PGO expérimental du moteur natif

Avec clang-cl et lld-link, ThinLTO est déjà actif. Pour tester le PGO dans
un dossier neuf, ouvrir une session PowerShell à la racine du dépôt. Définir
`$gen` (traduction contenant table.c) et `$iso` (disque correspondant).

```powershell
. ./tools/env.ps1
$build = Join-Path $PWD build/pgo-test
cmake -S . -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl "-DGEN_DIR=$gen" -DDOLN_TRAIN=ON -DDOLN_PROFILE=
cmake --build $build --parallel 8
$env:LLVM_PROFILE_FILE = "$build/runtime-%p.profraw"
$env:DOLN_USER_DIR = "$build/state"
$env:DOLN_RA = "0"
& "$build/dolnative.exe" $iso
# Quitter par la fenêtre pour écrire les compteurs de cette version.
$raw = (Get-ChildItem "$build/runtime-*.profraw").FullName
llvm-profdata merge -o "$build/runtime.profdata" $raw
llvm-profdata show --topn=20 "$build/runtime.profdata"
cmake -S . -B $build -DDOLN_TRAIN=OFF "-DDOLN_PROFILE=$build/runtime.profdata"
cmake --build $build --parallel 8
```

Les compteurs couvrent le moteur et MusyX. Les sources générées ne sont pas
instrumentées. Un compteur élevé indique une fréquence, sans indiquer le temps
CPU. Refaire le profil après modification du code. Pour revenir au témoin,
reconfigurer avec `-DDOLN_TRAIN=OFF -DDOLN_PROFILE=` et recompiler. Les
variables ci-dessus restent locales à la session PowerShell.

### Le menu

`python tools\dolnative.py` sans disque compile puis ouvre le menu des jeux
(`menu/`). Au premier lancement il demande le dossier des jeux, puis prépare en
arrière-plan les shaders connus des jeux identifiés. Le menu reconnaît les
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

## Vérification des ressources et des zones

    python -B tools/zone_audit.py jeu.iso --out inventaire.csv

L’outil lit chaque fichier de l’image locale et calcule son empreinte SHA-256.
Le CSV distingue les ressources reconnues et les modules sans point d’entrée
(no_prolog). Un groupe de fichiers peut correspondre à un décor, une salle,
une variante ou un module de menu. Une empreinte permet de repérer une
modification si l’on possède une référence pour la même édition du jeu.

Pour vérifier un parcours natif, utiliser un répertoire DOLN_USER_DIR
distinct par essai et activer DOLN_TRACE_DVD=1. Dans Mario Kart, vérifier
la lecture de Course/*.arc après la sélection du circuit. La vidéo
play1_50.thp ne prouve pas que le circuit a été chargé. Dans Mario Party,
les identifiants de DOLN_MP4_SWEEP sont ceux de la table des modules du
jeu, indiqués en tête de la colonne resource_group. Pour Mario Party 4
USA, DOLN_MP4_SWEEP=9,10,11 doit charger m401, m402 et m403, avec les
groupes sonores 18, 19 et 20. Vérifier également l’image après le départ,
le mixage et les transitions. Rejouer séparément les cas douteux.

    python -B tools/zone_audit.py jeu.iso --trace runtime.log --out lectures.csv

Avec le journal DOLN_TRACE_DVD de la même édition, cette commande associe
les demandes de zone aux lectures de fichiers qui suivent. Une lecture
ne garantit pas que la ressource a été affichée ou jouée. Pour Melee USA
(GALE01), contrôler aussi le mode de combat et le numéro du stage avec
DOLN_WATCH=80479D30,803FA260. Une démo peut charger un décor différent.

Pour obtenir les identifiants de zones de Melee USA révision 2, lire les
tables du jeu avec la commande suivante. Plusieurs identifiants peuvent
partager un décor. Le fichier CSV indique son nom sans extension régionale.

    python -B tools/zone_audit.py jeu.iso --melee-stages --out stages.csv

Pour Melee USA révision 2, activer aussi DOLN_PERF=1 et DOLN_WATCH_EVERY=20.
Après le chargement, vérifier les deux mots de contrôle pendant chaque
période du journal qui recouvre la fenêtre choisie avec la commande suivante.

    python -B tools/audit_native.py dossier --melee-stage 2 --start 24 --duration 30 --max-gap-ms 25

Pour isoler les attentes de compilation pendant une scène, activer
DOLN_TRACE_FIELDS=1 et DOLN_TRACE_PIPELINES=1 ensemble. Le rapport
pipeline_window utilise les horodatages réels des rafraîchissements voisins.
Le champ inside compte les attentes consignées dans la fenêtre. Le champ
uncertain recense celles dont l’intervalle chevauche une limite ou manque
d’une borne. Sans trace des pipelines, un zéro ne prouve rien sur les attentes.
Les bornes indiquent quand le message a été écrit, sans mesurer la durée
de la compilation.

Le bonus de trophées de Melee USA (zone 83) requiert une partie solo.
Utiliser DOLN_TRACE_DVD=1, DOLN_WATCH=80479D30,8049EDAC et les options de
mesure ci-dessus. Dans le fichier DOLN_MELEE_WARP, envoyer une seule
commande à la fois et attendre que le jeu la consomme.

1. Envoyer `3 -1` pour ouvrir le mode Classique.
2. Choisir un personnage et démarrer le premier combat.
3. En plein combat, envoyer `3 40` pour passer à la présentation du bonus.
4. Utiliser `--melee-stage 83` pendant le bonus après la présentation.
   Le contrôle attend GrNFg.dat, le mode 3, l’état 41 et un trophée initialisé.

La commande de combat de test `6 4 83` avec des combattants contourne
l’initialisation solo. Elle conduit à une assertion du jeu dans jobj.h.
L’identifiant 26 est aussi exclu de l’inventaire des zones utilisables.
GrIm.dat ne contient aucun paramètre pour cet identifiant. Utiliser 25.


Le contrôle exige le mode 6, l’état 4 et le numéro d’arène demandé.
Une transition, un relevé manquant ou un autre numéro invalide la mesure.

Pour rejouer la transition m532 → m533 → m534 de Mario Party 5 PAL,
activer DOLN_MP4_SWEEP=46,47,48, DOLN_MP4_SWEEP_SECS=7, DOLN_PERF=1 et
DOLN_TRACE_DVD=1. Conserver le journal complet d’un seul lancement.

    python -B tools/zone_audit.py jeu.iso --trace runtime.log --sweep 46,47,48 --out lectures.csv

Le contrôle exige les modules dans l’ordre et au moins deux relevés de
performance après leur chargement. Une erreur HuMem pendant le jeu ou
la sortie invalide le parcours avant la création du CSV. Vérifier aussi
les captures et le son, que ce contrôle ne mesure pas.

### Localiser les images lentes

DOLN_FRAME_TIMES enregistre les temps de présentation dans un nouveau
fichier CSV. Pour examiner les piles d’appels lors d’un second passage,
DOLN_PROFILE=62 démarre le profilage après 62 secondes et
DOLN_PROFILE_AFTER_MS=17.5 retient les échantillons pris au moins
17,5 ms après la dernière soumission d’image. Adapter le seuil à la
cadence du jeu, par exemple 21 ms pour une séquence à 50 Hz.

DOLN_TRACE_EVENTS=1 consigne les appels de 2 ms ou plus pour distinguer
la collecte des événements par Aurora du traitement de la surimpression.

La commande « python tools/audit_native.py dossier --start 60 --duration 30
--max-gap-ms 25 » analyse frames.csv et runtime.log. Elle signale les refus
d’effets audio, les recherches de fichiers en échec et les attentes graphiques
enregistrées. La fenêtre s’applique à la cadence. Les journaux et captures
PCM stéréo 16 bits ai.raw et musyx.raw sont examinés en entier. Un signal
présent ne confirme pas que toutes les voix sont jouées. L’option répétable
« --pair native.png reference.png » compare avec Pillow deux images de même
taille prises au même instant. Une différence de pixels seule ne prouve pas
un défaut de rendu.

DOLN_TRACE_FIELDS=1 ajoute au journal une ligne par retrace, même sans
nouvelle image. Après « field » viennent le numéro du retrace, son échéance,
l’entrée dans le traitement vidéo, la dernière copie GX depuis le retrace
précédent et la dernière lecture de manette enregistrée, puis deux indicateurs
(image en attente et présentation immédiate HSD). Les temps sont en ticks
QPC, avec la fréquence donnée par DOLN_FRAME_TIMES. Une copie ou une lecture
à zéro indique une mesure absente. La lecture est remise à zéro après chaque
ligne du CSV. Une copie GX ne mesure pas la fin du travail GPU. Ce journal
ajoute une charge, à désactiver pour les mesures de référence.

Les pourcentages du profil portent sur les échantillons retenus, y compris
les attentes. Ils ne donnent pas la proportion d’images lentes. Comparer
les temps d’image à part, sans profilage, sur le même passage et avec le
même état du cache graphique.
