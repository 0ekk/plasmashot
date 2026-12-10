#pragma once
namespace hyprcapture::plasma {
inline constexpr char exportPipeUsage[] = "Usage: hyprcapture-plasma --export-pipe REQUEST_FIFO";
int runExportPipeCli(int argc, char **argv);
}
