---
title: Claude wrote this film in a BASIC it was never trained on - Haeckel's Art Forms in Nature
hook: Claude, in a BASIC it never learned
tags: claude, claude code, ai coding, anthropic, jdBasic, basic, creative coding, generative art, demoscene, 3d engine, opengl, real-time rendering, ernst haeckel, art forms in nature, kunstformen der natur, radiolaria, jellyfish
playlist: none
series: films
---

Claude wrote this whole film in jdBasic, a programming language it was never trained on. jdBasic is our own BASIC dialect; it does not exist in the data Claude learned from. Everything Claude knows about it, it read while working: the language reference, the house rules and the examples in the repository.

What makes that work is the workshop around it:

- A language reference that says exactly what every builtin does and takes. If it is not in the reference, it does not exist, so nothing is guessed.
- A jdBasic MCP server, so Claude can try a line in a running interpreter before it builds on it.
- A linter and a strict compiler that catch a wrong guess before it runs.
- Eyes: the film writes check pictures, and Claude looks at them before it reports anything. A run that ends without an error proves nothing about the picture.
- A human who watched every run and said what was not good enough yet.

The film

Five plates in the manner of Ernst Haeckel's Art Forms in Nature (1899-1904) lie on a desk as engravings: radiolarians, medusae, siphonophores, diatoms and ammonites. Then the ink lifts off the paper. Each figure fills out and starts to swim, until the room is a dark sea of creatures drawn in line. At the end they settle into a plate of their own: plate 101.

Nothing is copied from the book. Every creature is computed from numbers:

- 164 creatures from five families, 749 parts, 3.8 million line vertices and 213,000 dots of ink.
- One jdBasic program of 3090 lines, written by Claude. The picture is drawn by SCENE, the 3D engine of jdBasic, straight from the interpreter, no compile step.
- The music is an original score, also written by Claude and played live by the jdBasic sequencer: 26 bars at 72 BPM, from C major on the desk down into F lydian in the deep sea and back.
- Every picture is a function of the frame number, 200 frames to the bar, so picture and music cannot drift apart.

The program plays the film live in a window. For this upload the same program wrote its frames one by one in 4K, so that you see every frame.

Try it yourself

On Windows, with jdBasic 1.4:
https://github.com/AtomiJD/jdBasic/releases/tag/v1.4.0

1. From that page download jdbasic-vibe-game-pack-windows-x64.zip.
2. Download the source code of the main branch from https://github.com/AtomiJD/jdBasic (Code, Download ZIP) and unpack it.
3. Inside it create a folder named build and unpack the game pack into it.
4. Start the film:

    jdb\films\haeckel\run.bat

While it runs:

    Mouse         draw a current the creatures lean into
    SPACE         every medusa beats at once and throws sparks
    1 to 5        call the radiolarian, medusa, siphonophore, diatom or ammonite past the camera
    H             print the picture in dots of ink
    G             take the paper grain away
    ESC           end

The plates: Ernst Haeckel, Kunstformen der Natur, 1899-1904 (public domain). The figures in the film are new, drawn from numbers after his style.
Music: original score, written by Claude and played in jdBasic.
