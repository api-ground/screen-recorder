#pragma once
#include "common.h"

// Headless-ish automated verification: encodes real MP4s (synthetic + real screen),
// probes them back through Media Foundation and writes selftest.json / selftest.log.
int RunSelftest(const std::wstring& outDir);

// Renders real UI windows and captures PNG screenshots of them.
int RunPreview(const std::wstring& outDir);
