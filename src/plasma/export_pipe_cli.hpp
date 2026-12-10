#pragma once
namespace plasmashot::plasma {
inline constexpr char exportPipeUsage[] = "Usage: plasmashot --export-pipe REQUEST_FIFO";
int runExportPipeCli(int argc, char **argv);
}
