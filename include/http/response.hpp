#pragma once
#include "httplib.h"

namespace nebula::http {
inline void set_cors(httplib::Response& res) {
    res.set_header("Access-Control-Allow-Headers", "Authorization, Content-Type, If-Match");
    res.set_header("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
}

} // namespace nebula::http
