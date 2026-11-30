#pragma once
// Registers native implementations. Session profiles decide which schemas are
// advertised; configuration tools require explicit allow/ask permissions.
void register_builtin_tools();
