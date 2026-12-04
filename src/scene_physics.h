#pragma once

#if defined(OPENGL) && defined(JOLT)

class VM;

void register_physics_builtins(VM& vm);

#endif
