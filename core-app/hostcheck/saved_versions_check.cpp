// Host check for saved_versions.hpp: files of a replaced map version are named, files in use and unknown ones are not.
// g++ -std=c++20 -I core-app/app/src/main/cpp core-app/hostcheck/saved_versions_check.cpp -o check && ./check
#include "saved_versions.hpp"

#include <cstdio>
#include <string>

int main() {
    using iosmaps::core::saved::replaced;
    const std::map<std::string, std::string> now{{"sat", "10491"}, {"ground", "20459763"}, {"dvmt", "20459763"}, {"lmodel", ""}};
    const auto current = [](const std::string& layer, int z, std::uint32_t x, std::uint32_t y, const std::string& name) {
        return name == layer + "-" + std::to_string(z) + "-" + std::to_string(x) + "-" + std::to_string(y) + "-00000000000000aa.imc";
    };
    int bad = 0;
    const auto want = [&](const char* name, bool gone) {
        const bool got = replaced(name, now, current);
        if (got != gone) ++bad;
        std::printf("%s %-46s %s\n", got == gone ? "ok " : "BAD", name, got ? "delete" : "keep");
    };
    want("sat-10491-15-9648-12316.bin", false);
    want("sat-10400-15-9648-12316.bin", true);
    want("ground-20459763-14-4823-6158.vmp4", false);
    want("ground-20416720-14-4823-6158.vmp4", true);
    want("dvmt-20459763-00000000deadbeef.bin", false);
    want("dvmt-2045976-00000000deadbeef.bin", true);      // a prefix of the version is another version
    want("lmodel-1-00000000deadbeef.bin", false);         // version not known: keep
    want("base-14-4823-6158-00000000000000aa.imc", false);
    want("base-14-4823-6158-00000000000000ab.imc", true);
    want("droads-15-9649-12315-ffffffffffffffff.imc", true);
    want("something-else.txt", false);
    want("notes", false);
    std::printf("failed: %d\n", bad);
    return bad ? 1 : 0;
}
