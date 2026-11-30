#include "config/env.hpp"

#include <cctype>
#include <cstdlib>

std::string expand_env_vars(const std::string& value) {
    std::string out;
    out.reserve(value.size());

    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '$') {
            out += value[i];
            continue;
        }

        const bool braced = i + 1 < value.size() && value[i + 1] == '{';
        size_t start = i + (braced ? 2 : 1);
        size_t end = start;
        while (end < value.size() && (std::isalnum(static_cast<unsigned char>(value[end])) || value[end] == '_')) {
            ++end;
        }

        if (start == end) {
            out += value[i];
            continue;
        }

        if (braced) {
            if (end >= value.size() || value[end] != '}') {
                out += value[i];
                continue;
            }
            i = end;
        } else {
            i = end - 1;
        }

        std::string name = value.substr(start, end - start);
        const char* env = std::getenv(name.c_str());
        if (env)
            out += env;
    }

    return out;
}
