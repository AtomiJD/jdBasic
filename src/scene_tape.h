#pragma once

class VM;

// TAPE.*: input recorded, replayed or fed frame by frame. Needs OPENGL.
void register_tape_builtins(VM& vm);
