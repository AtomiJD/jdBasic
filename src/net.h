#pragma once

#include <string>

class VM;

// NET.* builtins: TCP clients and servers and UDP sockets.
void register_net_builtins(VM& vm);

// Sets the text NET.ERROR$ answers.
void net_set_error(const std::string& msg);
