#pragma once

#include <optional>
#include <string>

enum class ProviderProtocol {
    InternalSse,
    OpenAIResponses,
    OpenAIChatCompletions,
    AnthropicMessages,
    BedrockConverse,
    BedrockInvoke,
    GoogleInteractions,
    GoogleGenerateContent,
};

std::string provider_protocol_name(ProviderProtocol protocol);
std::optional<ProviderProtocol> parse_provider_protocol(const std::string& value);

// Resolve a runtime protocol without coupling it to a commercial provider.
// Explicit config wins, followed by a catalog route, then compatibility rules
// for configurations created before protocols were first-class.
ProviderProtocol resolve_provider_protocol(const std::string& provider, const std::string& model, const std::string& url,
                                           const std::string& explicit_protocol = "");
