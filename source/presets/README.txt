KAWA's factory presets: the sounds that are built into the firmware (presets.txt lists them, in order).
Replace or add WAV files and edit presets.txt, then: python3 tools/gen_presets.py   (it checks the size against budget).

What is in it now (34 sounds): GeneralUser GS 2.0.3 by S. Christian Collins (free for any music use; see its LICENSE.txt) and two of your own samples.
- drums (drum_*.wav): the soundfont's drum kits, chosen as the closest to a TR-707's (each is stored at a low rate: kicks and toms very low,
  snares between, the bright sounds higher): BD 1, SNARE 1, SNARE 2, CLAP, HAT C, HAT O, RIM, COWBELL, TAMB (high-passed, with a smooth end),
  TOM, CRASH, RIDE (1.3 s at 22050 Hz);
- instruments (inst_*.wav): piano, two e pianos (DX = the soundfont's FM e piano, RHODES = its tine samples), nylon guitar, music box,
  vibraphone, marimba, orchestra hit, cello / upright bass / violin pizzicato, the held sounds ORGAN, STRING PAD, CHOIR, SYNBIG, VIOLIN 1 / 2,
  CELLO (each cut to a loop: turn LOOP on), and SYNBASS and MINOR STAB, which are the soundfont's raw waveforms (pulse / ramp: synth sounds,
  not recorded samples) put through a resonant low-pass whose cutoff falls (tools/make_instruments);
- sample_*.wav: WORM (16000 Hz, a chop sound: its slice markers are set where the hits are) and 808 BD (a long low kick, 6000 Hz), the user's own;
The pitched sounds are set so that C4 plays them as recorded (KAWA plays a melodic sample as recorded on that note), and each is
normalised on its own, so the levels are alike.

After the rate on a line of presets.txt: "loop" marks a sound made to loop (it keeps its start and its end as they are, and LOOP is on
when you choose it); "trim" starts it at its first real hit; "chop" makes it a chop sound with markers at the hits found in it.
Choosing a factory sound starts its sample edit, its loop and its ALIAS again (an edit of them shows the *).

The first starter set (synthesised, CC0 / public domain: made by tools/synth_presets.py) is kept in starter/.
