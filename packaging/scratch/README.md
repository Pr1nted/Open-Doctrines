# Open Doctrines on Scratch

`Open Doctrines On Scratch.sb3` is "Linux 6.1.14-rv32ima On Scratch" (see
NOTICE.md) with our kernel and the odnet extension inside. Open it in
TurboWarp, allow the extension to run without the sandbox, press the green
flag, and at the shell:

    od-install      # fetches this server, the 1939 map and the AI model from GitHub
    od-play 1       # one turn of 1939

`OpenDoctrinesServer` is the RV32 no-MMU bFLT build that `od-install` downloads.
Both are built by `tools/scratch/build_toolchain.sh` and `tools/scratch/make_sb3.py`.

It installs and runs. It is not yet playable in a browser: the emulator does
about 0.3 million instructions a second, and a turn is about 10^11.
