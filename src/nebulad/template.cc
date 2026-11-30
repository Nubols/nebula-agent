#include "nebulad/template.hpp"

std::map<std::string, std::string> flatten_json(const json& obj, const std::string& prefix) {
    std::map<std::string, std::string> out;
    if (!obj.is_object() && !obj.is_array())
        return out;

    if (obj.is_object()) {
        for (auto& [k, v] : obj.items()) {
            std::string key = prefix.empty() ? k : prefix + "." + k;
            if (v.is_object() || v.is_array()) {
                auto nested = flatten_json(v, key);
                out.insert(nested.begin(), nested.end());
            } else if (v.is_string()) {
                out[key] = v.get<std::string>();
            } else {
                out[key] = v.dump();
            }
        }
    } else { // array — expose first element as [0], [1], etc.
        for (size_t i = 0; i < obj.size(); ++i) {
            std::string key = prefix + "[" + std::to_string(i) + "]";
            auto nested = flatten_json(obj[i], key);
            out.insert(nested.begin(), nested.end());
        }
    }
    return out;
}

std::string render_template(const std::string& tmpl, const std::map<std::string, std::string>& vars) {
    std::string out;
    out.reserve(tmpl.size());
    size_t i = 0;
    while (i < tmpl.size()) {
        if (tmpl[i] == '{' && i + 1 < tmpl.size() && tmpl[i + 1] == '{') {
            size_t end = tmpl.find("}}", i + 2);
            if (end != std::string::npos) {
                std::string key = tmpl.substr(i + 2, end - i - 2);
                // trim whitespace
                size_t s = key.find_first_not_of(' ');
                size_t e = key.find_last_not_of(' ');
                if (s != std::string::npos)
                    key = key.substr(s, e - s + 1);
                auto it = vars.find(key);
                out += (it != vars.end()) ? it->second : "{{" + key + "}}";
                i = end + 2;
                continue;
            }
        }
        out += tmpl[i++];
    }
    return out;
}

std::string render_template(const std::string& tmpl, const json& obj) {
    return render_template(tmpl, flatten_json(obj));
}
