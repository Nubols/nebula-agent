#pragma once
#include "http/security.hpp"
#include "httplib.h"

// Registers all frontend API routes on svr.
// Call before svr.listen().
void setup_http_api(httplib::Server& svr, const HttpSecurityConfig& security);
