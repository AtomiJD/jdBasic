#pragma once

class VM;

// TAPE.*: input recorded, replayed or fed frame by frame. Needs OPENGL.
void register_tape_builtins(VM& vm);

// Ends a mode that `who` started, without writing a file.
void tape_reset(VM* who);
