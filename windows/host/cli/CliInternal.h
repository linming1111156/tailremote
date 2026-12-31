#pragma once
#include "Json.h"
#include <optional>
#include <string>
#include <vector>

namespace tv::cli {
int fail(const std::string& msg);
std::optional<JsonDoc> fetchStatus();
std::vector<std::string> collectStatusActions(const JsonDoc& statusDoc);
int emitStatus(const JsonDoc& statusDoc, bool includePeers);
int runStatus();
int runStart();
int runStop();
} // namespace tv::cli
