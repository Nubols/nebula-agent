#include "config/builtin_agents.hpp"
#include "configurer_profile.hpp"
#include <cstring>
#include <openssl/sha.h>

AgentDef bundled_configurer() {
    auto profile = parse_agent_md(kConfigurerProfile);
    profile.name = "configurer";
    profile.source_file = "bundled:configurer";
    unsigned char revision[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char*>(kConfigurerProfile), std::strlen(kConfigurerProfile), revision);
    profile.source_revision.assign(reinterpret_cast<const char*>(revision), sizeof(revision));
    return profile;
}
