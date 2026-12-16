KAWA's factory presets: the sounds that are built into the firmware (presets.txt lists them, in order).
Replace or add WAV files and edit presets.txt, then: python3 tools/gen_presets.py   (it checks the size against budget).

What is in it now (42 sounds), all from GeneralUser GS 2.0.3 by S. Christian Collins (free for any music use; see its LICENSE.txt):
- drums (drum_*.wav): the soundfont's drum kits, chosen as the closest to a TR-707's (each is stored at a low rate: kicks and toms very low,
  snares between, the bright sounds higher), in the order the first starter set had: BD 1, BD 2, SNARE 1, SNARE 2, CLAP, HAT C, HAT O,
  TOM LO, TOM HI, RIM, COWBELL, TAMB, TOM MID, CRASH, then RIDE and RIDE BELL;
- instruments (inst_*.wav): piano, e piano (Rhodes samples), nylon guitar, music box, vibraphone, marimba, orchestra hit, cello and upright
  bass pizzicato, violin pizzicato (all three from the pizzicato strings), the held sounds ORGAN, STRING PAD, CHOIR, 5TH PAD, VIOLIN, CELLO,
  UPRIGHT (each cut to a loop: turn LOOP on), and SYNBASS 1 / SYNBASS 2 and MINOR STAB, which are the soundfont's raw waveforms
  (pulse / ramp: synth sounds, not recorded samples) put through a resonant low-pass whose cutoff falls (tools/make_instruments);
- waveforms (wave_*.wav): SINE, TRIANGLE, SQUARE, PULSE 25, SAW (32 samples a cycle at 8372 Hz = C4) and white NOISE; all loop.
The pitched sounds are set so that C4 plays them as recorded (KAWA plays a melodic sample as recorded on that note), and each is
normalised on its own, so the levels are alike.

A "loop" at the end of a line in presets.txt marks a sound that was made to loop: it keeps its start and its end as they are
(no cut of the silence, no fade), so it joins up with itself.

The first starter set (synthesised, CC0 / public domain: made by tools/synth_presets.py) is kept in starter/.
