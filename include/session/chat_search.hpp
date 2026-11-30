#pragma once
#include "json.hpp"
#include <string>

// Workspace-local, rebuildable transcript index. Pagination follows ranking.
nlohmann::json search_chats(const std::string& query, int limit = 20, int offset = 0);
