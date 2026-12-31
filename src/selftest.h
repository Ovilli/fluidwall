#pragma once
// Checks engine and image loading without any screen. Returns the exit status.
int fw_selftest(const char *out_dir);   // out_dir: where to write pictures, or NULL
