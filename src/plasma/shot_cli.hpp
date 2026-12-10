#pragma once

namespace hyprcapture::plasma {
inline constexpr char shotUsage[] = "hyprcapture-plasma --shot [region|fullscreen|window] [--editor] [-o PATH|-o -] [--timeout SEC]";
int runShotCli(int argc, char **argv);
}
