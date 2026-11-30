#pragma once
#include "config/hooks.hpp"
#include "httplib.h"
void start_webhook_source(const HooksConfig& cfg, httplib::Server& server);
void configure_webhook_source(const HooksConfig& cfg, httplib::Server* server);
void install_http_diagnostics();
