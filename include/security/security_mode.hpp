#pragma once

#include <filesystem>
#include <optional>
#include <string>

enum class SecurityMode {
    Default,
    Sandbox,
    Full,
};

inline std::string security_mode_name(SecurityMode mode) {
    switch (mode) {
    case SecurityMode::Default:
        return "default";
    case SecurityMode::Sandbox:
        return "sandbox";
    case SecurityMode::Full:
        return "full";
    }
    return "default";
}

inline std::optional<SecurityMode> parse_security_mode(const std::string& value) {
    if (value == "default")
        return SecurityMode::Default;
    if (value == "sandbox")
        return SecurityMode::Sandbox;
    if (value == "full" || value == "full-access" || value == "full_access")
        return SecurityMode::Full;
    return std::nullopt;
}

// Resolves symlinks in the existing path prefix and verifies that a write target
// stays below workspace_root. This is a preflight for in-process file tools;
// child processes receive a kernel-enforced Landlock policy as well.
bool sandbox_write_path_allowed(const std::filesystem::path& workspace_root, const std::filesystem::path& target,
                                std::string* error = nullptr);

// Restricts the calling process and its descendants to filesystem writes below
// workspace_root (plus temporary directories) while leaving reads and execution
// unrestricted, using the OS mechanism in platform/sandbox.hpp. Must be called
// in a child after fork and before exec. Returns false without weakening policy.
bool apply_workspace_sandbox(const std::filesystem::path& workspace_root, std::string* error = nullptr);
