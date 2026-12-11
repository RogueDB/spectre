#include "config/external_deps.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

namespace rogue
{
    namespace
    {
        namespace fs = std::filesystem;

        std::string_view trimToml(std::string_view sv) noexcept
        {
            while(!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
            {
                sv.remove_prefix(1ULL);
            }

            while(!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
            {
                sv.remove_suffix(1ULL);
            }

            return sv;
        }

        std::string_view stripInlineComment(const std::string_view line) noexcept
        {
            bool inQuotes{ false };
            bool escaped{ false };
            for(size_t i{ 0ULL }; i < line.size(); ++i)
            {
                const char c{ line[i] };
                if(escaped)
                {
                    escaped = false;
                    continue;
                }

                if(c == '\\' && inQuotes)
                {
                    escaped = true;
                    continue;
                }

                if(c == '"')
                {
                    inQuotes = !inQuotes;
                    continue;
                }

                if(c == '#' && !inQuotes)
                {
                    return trimToml(line.substr(0ULL, i));
                }
            }
            return trimToml(line);
        }

        std::string unquoteTomlString(std::string_view val)
        {
            val = trimToml(val);
            if(val.size() >= 2ULL && val.front() == '"' && val.back() == '"')
            {
                val.remove_prefix(1ULL);
                val.remove_suffix(1ULL);
            }

            std::string out{};
            out.reserve(val.size());
            for(size_t i{ 0ULL }; i < val.size(); ++i)
            {
                if(val[i] == '\\' && (i + 1ULL) < val.size())
                {
                    const char next{ val[++i] };
                    if(next == 'n') out.push_back('\n');
                    else if(next == 't') out.push_back('\t');
                    else out.push_back(next);
                }
                else
                {
                    out.push_back(val[i]);
                }
            }
            return out;
        }

        std::string quoteTomlString(const std::string_view s)
        {
            std::string out{ "\"" };
            out.reserve(s.size() + 4ULL);
            for(const char c : s)
            {
                if(c == '\\' || c == '"') out.push_back('\\');

                out.push_back(c);
            }
            out.push_back('"');

            return out;
        }

        std::vector<std::string> parseTomlStringArray(std::string_view val)
        {
            std::vector<std::string> items{};
            val = trimToml(val);
            if(val.size() < 2ULL || val.front() != '[' || val.back() != ']') return items;

            val.remove_prefix(1ULL);
            val.remove_suffix(1ULL);

            bool inQuotes{ false };
            bool escaped{ false };
            size_t tokenStart{ 0ULL };

            for(size_t i{ 0ULL }; i <= val.size(); ++i)
            {
                const bool atEnd{ i == val.size() };
                const char c{ atEnd ? ',' : val[i] };

                if(!atEnd)
                {
                    if(escaped)
                    {
                        escaped = false;
                        continue;
                    }

                    if(c == '\\' && inQuotes)
                    {
                        escaped = true;
                        continue;
                    }

                    if(c == '"')
                    {
                        inQuotes = !inQuotes;
                        continue;
                    }
                }

                if(c == ',' && !inQuotes)
                {
                    const std::string_view elem{ trimToml(val.substr(tokenStart, i - tokenStart)) };
                    if(!elem.empty())
                    {
                        items.push_back(unquoteTomlString(elem));
                    }

                    tokenStart = i + 1ULL;
                }
            }
            return items;
        }

        Language parseTomlLanguage(const std::string_view s) noexcept
        {
            if(s == "c") return Language::C;

            if(s == "cpp" || s == "c++") return Language::Cpp;

            if(s == "go") return Language::Go;

            if(s == "javascript" || s == "js") return Language::JavaScript;

            if(s == "rust" || s == "rs") return Language::Rust;

            if(s == "java") return Language::Java;

            if(s == "csharp" || s == "c#") return Language::CSharp;

            if(s == "python" || s == "py") return Language::Python;

            if(s == "proto") return Language::Proto;

            if(s == "typescript" || s == "ts") return Language::TypeScript;

            if(s == "markdown" || s == "md") return Language::Markdown;

            return Language::None;
        }

        std::string_view languageToTomlString(const Language lang) noexcept
        {
            switch(lang)
            {
            case Language::C:          return "c";
            case Language::Cpp:        return "cpp";
            case Language::Go:         return "go";
            case Language::JavaScript: return "javascript";

            case Language::Rust:       return "rust";
            case Language::Java:       return "java";
            case Language::CSharp:     return "csharp";
            case Language::Python:     return "python";

            case Language::Proto:      return "proto";
            case Language::TypeScript: return "typescript";
            case Language::Markdown:   return "markdown";
            default:                   return "auto";
            }
        }
    } // namespace

    std::string externalDepsConfigPath(const std::string_view workspaceDir)
    {
        if(workspaceDir.empty()) return ".spectre/deps.toml";

        return (fs::path{ workspaceDir } / ".spectre" / "deps.toml").generic_string();
    }

    std::vector<ExternalDepRoot> loadExternalDepsToml(const std::string_view workspaceDir)
    {
        std::vector<ExternalDepRoot> roots{};
        std::ifstream in{ externalDepsConfigPath(workspaceDir) };
        if(!in.is_open()) return roots;

        ExternalDepRoot current{};
        bool inSection{ false };
        std::string rawLine{};

        while(std::getline(in, rawLine))
        {
            const std::string_view line{ stripInlineComment(rawLine) };
            if(line.empty()) continue;

            if(line == "[[external_index]]")
            {
                if(inSection && !current.m_path.empty())
                {
                    roots.push_back(std::move(current));
                }

                current = ExternalDepRoot{};
                inSection = true;
                continue;
            }

            if(!inSection) continue;

            const size_t eq{ line.find('=') };
            if(eq == std::string_view::npos) continue;

            const std::string_view key{ trimToml(line.substr(0ULL, eq)) };
            const std::string_view val{ trimToml(line.substr(eq + 1ULL)) };

            if(key == "name")
            {
                current.m_name = unquoteTomlString(val);
            }
            else if(key == "path")
            {
                current.m_path = unquoteTomlString(val);
            }
            else if(key == "language")
            {
                current.m_language = parseTomlLanguage(unquoteTomlString(val));
            }
            else if(key == "include_extensionless")
            {
                current.m_includeExtensionless = (val == "true" || val == "1");
            }
            else if(key == "include")
            {
                current.m_includeGlobs = parseTomlStringArray(val);
            }
            else if(key == "exclude")
            {
                current.m_excludeGlobs = parseTomlStringArray(val);
            }
            else if(key == "max_file_bytes")
            {
                size_t parsed{ 0ULL };
                if(std::from_chars(val.data(), val.data() + val.size(), parsed).ec == std::errc{} && parsed > 0ULL)
                {
                    current.m_maxFileBytes = parsed;
                }
            }
        }

        if(inSection && !current.m_path.empty())
        {
            roots.push_back(std::move(current));
        }

        for(ExternalDepRoot& r : roots)
        {
            if(r.m_name.empty())
            {
                r.m_name = fs::path{ r.m_path }.filename().generic_string();
                if(r.m_name.empty()) r.m_name = r.m_path;
            }
        }

        return roots;
    }

    bool saveExternalDepsToml(const std::string_view workspaceDir, const std::vector<ExternalDepRoot>& roots)
    {
        if(workspaceDir.empty()) return false;

        std::error_code ec{};
        const fs::path spectreDir{ fs::path{ workspaceDir } / ".spectre" };
        fs::create_directories(spectreDir, ec);
        if(ec) return false;

        std::ofstream out{ spectreDir / "deps.toml", std::ios::trunc };
        if(!out.is_open()) return false;

        out << "# External Dependency Index Configuration\n";
        out << "# Managed via Space + ; + e or edited manually.\n\n";

        auto writeArray = [&out](const std::string_view key, const std::vector<std::string>& arr)
        {
            if(arr.empty()) return;

            out << key << " = [";
            for(size_t i{ 0ULL }; i < arr.size(); ++i)
            {
                if(i > 0ULL) out << ", ";

                out << quoteTomlString(arr[i]);
            }
            out << "]\n";
        };

        for(const ExternalDepRoot& r : roots)
        {
            out << "[[external_index]]\n";
            out << "name = " << quoteTomlString(r.m_name) << "\n";
            out << "path = " << quoteTomlString(r.m_path) << "\n";
            if(r.m_language != Language::None)
            {
                out << "language = " << quoteTomlString(languageToTomlString(r.m_language)) << "\n";
            }

            out << "include_extensionless = " << (r.m_includeExtensionless ? "true" : "false") << "\n";
            writeArray("include", r.m_includeGlobs);
            writeArray("exclude", r.m_excludeGlobs);
            out << "max_file_bytes = " << r.m_maxFileBytes << "\n\n";
        }

        return out.good();
    }

    ExternalDepRoot makeDefaultExternalDepRoot(const std::string_view workspaceDir, const std::string_view chosenDir)
    {
        ExternalDepRoot root{};
        std::error_code ec{};
        const fs::path wsPath{ fs::weakly_canonical(fs::path{ workspaceDir }, ec) };
        const fs::path targetPath{ fs::weakly_canonical(fs::path{ chosenDir }, ec) };

        // Store relative path if inside workspace (e.g. "bazel-bin/external" or "node_modules"),
        // otherwise store canonical absolute path (e.g. "/usr/include/c++/16").
        std::string storedPath{ targetPath.generic_string() };
        if(!wsPath.empty() && !targetPath.empty())
        {
            const fs::path rel{ fs::relative(targetPath, wsPath, ec) };
            if(!ec && !rel.empty() && !rel.generic_string().starts_with(".."))
            {
                storedPath = rel.generic_string();
            }
        }

        root.m_path = storedPath;
        root.m_name = targetPath.filename().generic_string();
        if(root.m_name.empty()) root.m_name = storedPath;

        // Smart defaults for common ecosystems
        if(storedPath.find("include/c++") != std::string::npos || storedPath.find("libcxx") != std::string::npos)
        {
            root.m_language = Language::Cpp;
            root.m_includeExtensionless = true;
        }
        else if(storedPath.find("node_modules") != std::string::npos)
        {
            root.m_includeGlobs = { "**/*.d.ts", "**/*.h" };
            root.m_excludeGlobs = { "**/.pnpm/**", "**/test/**", "**/tests/**" };
        }
        else if(storedPath.find("bazel-") != std::string::npos)
        {
            root.m_includeGlobs = { "**/*.h", "**/*.hpp", "**/*.hh", "**/*.inc" };
            root.m_excludeGlobs = { "**/test/**", "**/tests/**" };
        }
        else
        {
            root.m_excludeGlobs = { "**/test/**", "**/tests/**", "**/.git/**" };
        }

        return root;
    }
}