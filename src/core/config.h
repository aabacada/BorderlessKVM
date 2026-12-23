#pragma once

#include "core/types.h"

#include <string>

namespace bkvm {

bool LoadConfig(const std::string& path_utf8, AppConfig& cfg);
bool SaveConfig(const std::string& path_utf8, const AppConfig& cfg);
void EnsureConfigDefaults(AppConfig& cfg, const std::string& default_machine_name);

} // namespace bkvm
