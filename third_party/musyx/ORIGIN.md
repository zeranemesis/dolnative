# MusyX

Copie de la décompilation de MusyX par AxioDL (licence MIT, voir `LICENSE`) :

- dépôt : https://github.com/AxioDL/musyx, branche `sdl3`, commit `a2b978d` ;
- plus les modifications locales faites pour PartyBoard (Marioparty4,
  `extern/musyx`), dont le backend PC `src/musyx/runtime/hw_pc.c`, qui mixe
  en logiciel vers SDL ce que la console mixait sur son DSP. Ces
  modifications n'existaient que dans ce checkout.
- `port_include/port/audio_lifetime.h` vient de PartyBoard
  (`include/port/audio_lifetime.h`) : déclarations des accroches de
  diagnostic, laissées vides par `runtime/musyx_host.c`.

- `salSetOutputGain` (`hw_pc.c`) est de dolnative : le volume choisi dans les
  menus.

Copiée le 2026-11-26. Pour la mettre à jour, recopier `src`, `include` et
`LICENSE` depuis la source.
- `seq.c` et `synthmacros.c` ne cherchent les réglages de diagnostic (variables,
  fichier témoin) qu'une fois, et non à chaque note : dolnative.
