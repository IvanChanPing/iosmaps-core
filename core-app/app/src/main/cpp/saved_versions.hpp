#pragma once
// Which saved map files belong to a replaced map version (owner 2026-12-25: "when one or two get replaced it shouldn't just
// hold them in storage"). Pure name rules, no file access; core.cpp dropReplacedFiles deletes what this names.
// Check: core-app/hostcheck/saved_versions_check.cpp.
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <string>

namespace iosmaps::core::saved {

// Names (core.cpp): "<kind>-<version>-....bin/.vmp4" for downloads, "<layer>-<z>-<x>-<y>-<hash>.imc" for built tiles, whose
// hash covers version and stylesheet. `versions` = version in use per kind; an empty one means "not known", keep its files.
// `isCurrentBuilt(layer, z, x, y, name)` = the file the app would open for that tile now. Anything unrecognised is kept.
inline bool replaced(const std::string& name, const std::map<std::string, std::string>& versions,
                     const std::function<bool(const std::string&, int, std::uint32_t, std::uint32_t, const std::string&)>& isCurrentBuilt) {
    char layer[16];
    int z = 0, used = 0;
    unsigned x = 0, y = 0;
    unsigned long long hash = 0;
    if (std::sscanf(name.c_str(), "%15[a-z]-%d-%u-%u-%16llx.imc%n", layer, &z, &x, &y, &hash, &used) == 5 && used > 0 &&
        static_cast<std::size_t>(used) == name.size())
        return !isCurrentBuilt(layer, z, x, y, name);
    const auto first = name.find('-');
    if (first == std::string::npos) return false;
    const auto second = name.find('-', first + 1);
    if (second == std::string::npos) return false;
    const auto it = versions.find(name.substr(0, first));
    return it != versions.end() && !it->second.empty() && name.compare(first + 1, second - first - 1, it->second) != 0;
}

}  // namespace iosmaps::core::saved
