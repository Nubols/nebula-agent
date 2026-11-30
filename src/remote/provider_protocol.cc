#include "remote/provider_protocol.hpp"

#include "remote/model_catalog.hpp"

#include <algorithm>
#include <cctype>

namespace {

std::string normalized(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        if (ch == '-')
            return '_';
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

} // namespace

std::string provider_protocol_name(ProviderProtocol protocol) {
    switch (protocol) {
    case ProviderProtocol::InternalSse:
        return "internal_sse";
    case ProviderProtocol::OpenAIResponses:
        return "openai_responses";
    case ProviderProtocol::OpenAIChatCompletions:
        return "openai_chat_completions";
    case ProviderProtocol::AnthropicMessages:
        return "anthropic_messages";
    case ProviderProtocol::BedrockConverse:
        return "bedrock_converse";
    case ProviderProtocol::BedrockInvoke:
        return "bedrock_invoke";
    case ProviderProtocol::GoogleInteractions:
        return "google_interactions";
    case ProviderProtocol::GoogleGenerateContent:
        return "google_generate_content";
    }
    return "internal_sse";
}

std::optional<ProviderProtocol> parse_provider_protocol(const std::string& value) {
    const std::string name = normalized(value);
    if (name.empty())
        return std::nullopt;
    if (name == "internal" || name == "internal_sse")
        return ProviderProtocol::InternalSse;
    if (name == "responses" || name == "openai_responses")
        return ProviderProtocol::OpenAIResponses;
    if (name == "chat_completions" || name == "openai_chat_completions" || name == "openai_compatible")
        return ProviderProtocol::OpenAIChatCompletions;
    if (name == "messages" || name == "anthropic_messages")
        return ProviderProtocol::AnthropicMessages;
    if (name == "converse" || name == "bedrock_converse")
        return ProviderProtocol::BedrockConverse;
    if (name == "invoke" || name == "bedrock_invoke")
        return ProviderProtocol::BedrockInvoke;
    if (name == "interactions" || name == "google_interactions")
        return ProviderProtocol::GoogleInteractions;
    if (name == "generate_content" || name == "google_generate_content")
        return ProviderProtocol::GoogleGenerateContent;
    return std::nullopt;
}

ProviderProtocol resolve_provider_protocol(const std::string& provider, const std::string& model, const std::string& url,
                                           const std::string& explicit_protocol) {
    if (auto parsed = parse_provider_protocol(explicit_protocol))
        return *parsed;

    if (auto route = find_runtime_model(model))
        return route->protocol;

    const std::string provider_name = normalized(provider);
    if (provider_name == "codex" || provider_name == "openai-chatgpt")
        return ProviderProtocol::OpenAIResponses;
    if (provider_name == "openai" || provider_name == "nvidia")
        return ProviderProtocol::OpenAIChatCompletions;

    if (url.find("/responses") != std::string::npos)
        return ProviderProtocol::OpenAIResponses;
    if (url.find("/chat/completions") != std::string::npos)
        return ProviderProtocol::OpenAIChatCompletions;
    if (url.find("/messages") != std::string::npos)
        return ProviderProtocol::AnthropicMessages;
    return ProviderProtocol::InternalSse;
}
