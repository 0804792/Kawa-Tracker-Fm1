KAWA's factory presets: the sounds that are built into the firmware (presets.txt lists them, in order).
Replace or add WAV files and edit presets.txt, then: python3 tools/gen_presets.py   (it checks the size against budget).

What is in it now (35 sounds): GeneralUser GS 2.0.3 by S. Christian Collins (free for any music use; see its LICENSE.txt) and two of your own samples.
- drums (drum_*.wav): the soundfont's drum kits, chosen as the closest to a TR-707's (each is stored at a low rate: kicks and toms very low,
  snares between, the bright sounds higher): BD 1, SNARE 1, SNARE 2, CLAP, HAT C, HAT O, RIM, COWBELL, TAMB (high-passed, with a smooth end),
  TOM, CRASH, RIDE (1.3 s at 22050 Hz);
- instruments (inst_*.wav): piano, two e pianos (DX = the soundfont's FM e piano, RHODES = its tine samples), nylon guitar, music box,
  vibraphone, marimba, orchestra hit, cello / upright bass / violin pizzicato, the held sounds ORGAN, STRING PAD, CHOIR, SYNBIG, VIOLIN 1 / 2,
  CELLO (each cut to a loop: turn LOOP on), and SYNBASS and MINOR STAB, which are the soundfont's raw waveforms (pulse / ramp: synth sounds,
  not recorded samples) put through a resonant low-pass whose cutoff falls (tools/make_instruments);
- sample_*.wav: WORM (11025 Hz) and 808 BD (a long low kick, 2000 Hz), the user's own;
- wave_noise.wav: white NOISE; it loops. (tools/make_instruments/mk_wave.py also makes SINE, TRIANGLE, SQUARE, PULSE 25 and SAW; they are not in the set.)
The pitched sounds are set so that C4 plays them as recorded (KAWA plays a melodic sample as recorded on that note), and each is
normalised on its own, so the levels are alike.

A "loop" at the end of a line in presets.txt marks a sound that was made to loop: it keeps its start and its end as they are
(no cut of the silence, no fade), so it joins up with itself.

The first starter set (synthesised, CC0 / public domain: made by tools/synth_presets.py) is kept in starter/.
