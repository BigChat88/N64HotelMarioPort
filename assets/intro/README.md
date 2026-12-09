# intro/

Images for the "powered by libdragon" dragon shown when the cartridge starts
(see [port/n64/intro_n64.c](../../port/n64/intro_n64.c)). `dragon1.png`..`dragon4.png`
are the four line-art layers (head, body, tail, wordmark) that get rotated,
scaled and faded in to animate the dragon "jumping" onto the screen.

They come from [lambertjamesd/n64brew2025](https://github.com/lambertjamesd/n64brew2025)
(`assets/images/intro/`), which in turn sourced them from the N64brew-GameJam2024
repository (Copyright (c) 2024 N64brew, MIT licensed; see the license header in
`port/n64/intro_n64.c`). The N64 Doom and Dark Forces ports use the same images.

`tools/build_n64.py` turns each one into `build/n64/fs/dragonN.i8` (no extra tools
needed): the grayscale value is used as both intensity and alpha, so black areas
are transparent and the line art is tinted with the RDP's primitive colour.
