# radiocercanias
An overlay app for F4HWN's radio firmware for Quansheng radios. In Spain, repeater outputs from the rail network, around 447 MHz, have a constant loud tone of about 2300 Hz while nobody is talking.

The app sweeps 447.000-449.000 MHz in 12.5 kHz steps (161 channels, FM) with
the speaker muted, and locks on the strongest signal if it is 10 dB above the
band average. After the signal has been gone for 2 seconds it sweeps again. A
stronger signal that appears while locked is ignored until then.

The frequent short data bursts do come through, but they're nowhere near as painful as the tone.

I've tested this on a couple trips, and seems to work well enough. I'm an old school php coder, and although I did review the code, this had plenty of AI help.

| Key | Action |
|---|---|
| F | level: STRICT (75 % purity), NORMAL (65 %), LOOSE (55 %) |
| SIDE1 | bypass |
| * | sweep again now |
| MENU | while locked: skip this frequency and its neighbours until EXIT |
| EXIT | quit |

Build: `./compile-app.sh tonefilter` from the repository root, or `./build.sh`
here with `arm-none-eabi-gcc` on the PATH.
