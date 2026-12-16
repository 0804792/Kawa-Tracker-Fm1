How the instrument WAVs in presets/ were made (so they can be made again, or others taken the same way).
Needs: python3 with numpy, and GeneralUser-GS.sf2 (https://github.com/mrbumpy409/GeneralUser-GS, free for any music use).
  GUGS_SF2=/path/GeneralUser-GS.sf2 python3 mk_inst.py OUTDIR spec1.json     (the instruments)
  python3 mk_wave.py OUTDIR                                                   (the waveforms and noise)
spec1.json: "decay" = the sound as it starts (and, with "ext", a short looped sample carried on and left to die away);
"loop" = the held part of the sample, cut to a whole number of its loops so it joins up; "synth" = the raw waveform of the
soundfont through a resonant low-pass with a falling cutoff. knat is the key the sample is taken from; every sound is
re-pitched so that C4 plays it as recorded; dur is in seconds and rate in Hz.
The drums: GUGS_SF2=/path/GeneralUser-GS.sf2 python3 mk_drums.py OUTDIR spec_drums.json (the kit and the sample's name, how long, what rate).
