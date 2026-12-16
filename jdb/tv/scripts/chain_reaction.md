---
title: Claude Code wrote this BASIC program: one push, 4,109 dominoes - Chain Reaction in jdBasic (4K)
hook: 1 push, 4,109 dominoes
tags: domino, dominoes, chain reaction, rube goldberg, physics simulation, jolt physics, jdBasic, basic, creative coding, demoscene, 3d engine, opengl, real-time rendering, claude, claude code, ai coding
playlist: none
series: films
---

One steel ball rolls down a ramp. What follows is a chain of twelve stations that ends with 4,059 dominoes falling in a wave and turning into a screen. Nothing here was filmed and nothing was animated in a 3D editor: it is one program in jdBasic, our own BASIC dialect, written by Claude.

Chapters

0:00 Creating a toy universe
0:13 The steel ball
0:23 The marble lift and the loop
0:36 Candle, scissors, wrecking ball
0:49 The express
1:02 The last dominoes
1:10 The dominoes become a screen
1:38 jdBasic
1:52 The end

What you see

- 4,109 pieces that have to fall: 4,103 dominoes and 6 big books. 4,059 of the dominoes are the pixels of a screen, 99 x 41.
- 4,237 rigid bodies and 27 joints at the start, computed by the physics engine in steps of 1/240 of a second. The ball, the seesaw, the marble in the loop, the wrecking ball and every domino move by physics. The lift, the train and the camera follow the program.
- The numbers in the corner are read from the running simulation.
- Every stone strikes a note as it falls, so the machine plays its own music. All sounds are computed in the program, there are no samples.
- The wood, the labels and the toys are made by the program as well.

The program plays the film live in a window. For this upload the same program computed its frames one by one in 4K, so that you see every frame.

Try it yourself

On Windows, with jdBasic 1.4:
https://github.com/AtomiJD/jdBasic/releases/tag/v1.4.0

1. From that page download jdbasic-vibe-game-pack-windows-x64.zip.
2. Download the source code of the main branch from https://github.com/AtomiJD/jdBasic (Code, Download ZIP) and unpack it.
3. Inside it create a folder named build and unpack the game pack into it.
4. Start the film:

    jdb\films\chain_reaction\run.bat

While it runs:

    SPACE         let the ball go before the title is over
    H             hide the console and the counters
    M             switch the chords under the notes off and on
    ESC           end

No domino was harmed. All of them were knocked over.
