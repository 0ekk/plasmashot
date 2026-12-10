#pragma once

namespace plasmashot::plasma {
inline constexpr char shotUsage[] = "plasmashot --shot [region|fullscreen|window] [--editor] [-o PATH|-o -] [--timeout SEC]";
int runShotCli(int argc, char **argv);
}
