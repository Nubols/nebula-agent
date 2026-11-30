#pragma once
namespace httplib {
class Server;
}
namespace nebula::http {
// HTTP serialization and registration only; runtime services own mutations.
void setup_configuration_routes(httplib::Server& server);
} // namespace nebula::http
