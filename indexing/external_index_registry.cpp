#include "indexing/external_index_registry.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <system_error>
#include <unordered_set>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace rogue
{
    namespace
    {
        namespace fs = std::filesystem;

        std::string normalizeDirKey(const std::string_view dir)
        {
            if(dir.empty()) return {};

            std::error_code ec{};
            const fs::path p{ fs::weakly_canonical(fs::path{ dir }, ec) };
            return (ec ? fs::path{ dir }.lexically_normal() : p).generic_string();
        }

        fs::path resolveCacheDirectory(const std::string_view workspaceRootDir)
        {
            std::error_code ec{};
#ifdef _WIN32
            if(const char* localApp{ std::getenv("LOCALAPPDATA") })
            {
                const fs::path dir{ fs::path{ localApp } / "spectre" / "ext_cache" };
                fs::create_directories(dir, ec);
                if(!ec) return dir;
            }
#else
            if(const char* xdg{ std::getenv("XDG_CACHE_HOME") })
            {
                const fs::path dir{ fs::path{ xdg } / "spectre" / "ext_cache" };
                fs::create_directories(dir, ec);
                if(!ec) return dir;
            }
            if(const char* home{ std::getenv("HOME") })
            {
                const fs::path dir{ fs::path{ home } / ".cache" / "spectre" / "ext_cache" };
                fs::create_directories(dir, ec);
                if(!ec) return dir;
            }
#endif
            const fs::path fallback{ fs::path{ workspaceRootDir } / ".spectre" / "ext_cache" };

            fs::create_directories(fallback, ec);
            return fallback;
        }

        fs::path computeCacheFilePath(const fs::path& cacheDir, const std::string_view canonicalRoot)
        {
            const uint64_t hash{ computeIndexFnv1a64(reinterpret_cast<const uint8_t*>(canonicalRoot.data()), canonicalRoot.size()) };
            std::ostringstream oss{};

            oss << "ext_" << std::hex << std::setw(16) << std::setfill('0') << hash << ".idx";
            return cacheDir / oss.str();
        }

        bool globMatchImpl(std::string_view pat, std::string_view str) noexcept
        {
            while(!pat.empty())
            {
                if(pat.starts_with("**/"))
                {
                    pat.remove_prefix(3ULL);
                    if(globMatchImpl(pat, str)) return true;

                    while(!str.empty())
                    {
                        const size_t slash{ str.find('/') };
                        if(slash == std::string_view::npos) break;

                        str.remove_prefix(slash + 1ULL);
                        if(globMatchImpl(pat, str)) return true;
                    }
                    return false;
                }

                if(pat.front() == '*')
                {
                    if(pat.size() >= 2ULL && pat[1] == '*')
                    {
                        pat.remove_prefix(2ULL);
                        if(pat.empty()) return true;

                        for(size_t i{ 0ULL }; i <= str.size(); ++i)
                        {
                            if(globMatchImpl(pat, str.substr(i))) return true;
                        }

                        return false;
                    }

                    pat.remove_prefix(1ULL);
                    for(size_t i{ 0ULL }; i <= str.size(); ++i)
                    {
                        if(globMatchImpl(pat, str.substr(i))) return true;

                        if(i < str.size() && str[i] == '/') break;
                    }
                    return false;
                }

                if(str.empty()) return false;

                if(pat.front() == '?' && str.front() != '/')
                {
                    pat.remove_prefix(1ULL);
                    str.remove_prefix(1ULL);
                    continue;
                }

                if(pat.front() != str.front()) return false;

                pat.remove_prefix(1ULL);
                str.remove_prefix(1ULL);
            }
            return str.empty();
        }

        bool matchesAnyGlob(const std::vector<std::string>& globs, const std::string_view relPath) noexcept
        {
            for(const std::string& g : globs)
            {
                if(globMatchImpl(g, relPath)) return true;
            }

            return false;
        }

        Language detectExternalFileLanguage(
            const fs::path& fullPath,
            const Language configuredLang,
            const bool allowExtensionless)
        {
            const std::string ext{ fullPath.extension().generic_string() };
            if(ext.empty())
            {
                if(!allowExtensionless) return Language::None;

                // Sniff first 256 bytes to skip ELF/Mach-O binaries in bazel-bin or /usr
                std::ifstream in{ fullPath, std::ios::binary };
                if(!in.is_open()) return Language::None;

                char probe[256]{};
                in.read(probe, sizeof(probe));
                const std::streamsize n{ in.gcount() };
                if(n <= 0) return Language::None;

                for(std::streamsize i{ 0 }; i < n; ++i)
                {
                    if(probe[i] == '\0') return Language::None;
                }

                return (configuredLang != Language::None) ? configuredLang : Language::Cpp;
            }

            if(ext == ".h"
                || ext == ".hpp"
                || ext == ".hh"
                || ext == ".hxx"
                || ext == ".ipp"
                || ext == ".tcc"
                || ext == ".cc"
                || ext == ".cpp"
                || ext == ".cxx"
                || ext == ".inc")
            {
                return Language::Cpp;
            }

            if(ext == ".c") return (configuredLang == Language::Cpp) ? Language::Cpp : Language::C;

            if(ext == ".go") return Language::Go;

            if(ext == ".rs") return Language::Rust;

            if(ext == ".py" || ext == ".pyi") return Language::Python;

            if(ext == ".ts" || ext == ".tsx") return Language::TypeScript;

            if(ext == ".js" || ext == ".jsx" || ext == ".mjs") return Language::JavaScript;

            if(ext == ".java") return Language::Java;

            if(ext == ".cs") return Language::CSharp;

            if(ext == ".proto") return Language::Proto;

            return Language::None;
        }

        int64_t toMtimeNanoseconds(const fs::file_time_type ftime) noexcept
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(ftime.time_since_epoch()).count();
        }

#ifndef _WIN32
        struct PosixInodeKey
        {
            uint64_t m_dev{ 0ULL };
            uint64_t m_ino{ 0ULL };
            constexpr bool operator==(const PosixInodeKey& o) const noexcept = default;
        };

        struct PosixInodeHash
        {
            size_t operator()(const PosixInodeKey& k) const noexcept
            {
                return std::hash<uint64_t>{}(k.m_dev ^ (k.m_ino * 0x9E3779B97F4A7C15ULL));
            }
        };
#endif
    } // namespace

    std::vector<ExternalDepStatus> ExternalIndexRegistry::syncWorkspaceRoots(
        const WorkspaceId wsId,
        const std::string_view workspaceRootDir,
        const std::vector<ExternalDepRoot>& roots,
        const bool forceRebuild,
        const uint32_t extractorVersion,
        const ExternalFileExtractorFn extractor)
    {
        const std::string normWsDir{ normalizeDirKey(workspaceRootDir) };
        const fs::path cacheDir{ resolveCacheDirectory(workspaceRootDir) };

        std::vector < std::pair<ExternalDepRoot, std::shared_ptr < ManagedRoot>> > workList{};
        std::vector<WorkspaceBinding> nextBindings{};
        workList.reserve(roots.size());
        nextBindings.reserve(roots.size());

        {
            std::unique_lock lock{ m_mutex };
            if(!normWsDir.empty()) m_workspaceIdByDir[normWsDir] = wsId;

            for(const ExternalDepRoot& cfg : roots)
            {
                if(cfg.m_path.empty()) continue;

                fs::path resolved{ cfg.m_path };
                if(resolved.is_relative() && !workspaceRootDir.empty())
                {
                    resolved = fs::path{ workspaceRootDir } / resolved;
                }

                std::error_code ec{};
                const fs::path canonPath{ fs::weakly_canonical(resolved, ec) };
                const std::string canonStr{ (ec ? resolved.lexically_normal() : canonPath).generic_string() };

                std::shared_ptr<ManagedRoot>& slot{ m_rootsByCanonicalPath[canonStr] };
                if(!slot)
                {
                    slot = std::make_shared<ManagedRoot>();
                    slot->m_canonicalRoot = canonStr;
                    slot->m_cacheFile = computeCacheFilePath(cacheDir, canonStr);
                }

                nextBindings.push_back(WorkspaceBinding{ .m_depName = cfg.m_name, .m_configuredPath = cfg.m_path, .m_canonicalRoot = canonStr });
                workList.emplace_back(cfg, slot);
            }

            m_bindingsByWorkspace[wsId] = std::move(nextBindings);
        }

        std::vector<ExternalDepStatus> statuses{};
        statuses.reserve(workList.size());

        for(auto& [cfg, managed] : workList)
        {
            RepoSymbolIndex& idx{ *managed->m_index };
            if(forceRebuild)
            {
                idx.clear();
                managed->m_cacheLoaded = true;
            }
            else if(!managed->m_cacheLoaded)
            {
                (void)idx.loadFromFile(managed->m_cacheFile, extractorVersion);
                managed->m_cacheLoaded = true;
            }

            std::error_code ec{};
            const fs::path rootFsPath{ managed->m_canonicalRoot };
            if(!fs::exists(rootFsPath, ec) || !fs::is_directory(rootFsPath, ec))
            {
                statuses.push_back(ExternalDepStatus{ .m_path = cfg.m_path, .m_indexedFiles = idx.fileCount(), .m_symbolCount = idx.symbolCount(), .m_indexing = false });
                continue;
            }

            bool mutated{ forceRebuild };
            std::unordered_set<std::string> seenRelPaths{};

#ifndef _WIN32
            std::unordered_set<PosixInodeKey, PosixInodeHash> visitedDirs{};
#else
            std::unordered_set<std::string> visitedDirs{};
#endif

            fs::recursive_directory_iterator it{
                rootFsPath,
                fs::directory_options::follow_directory_symlink | fs::directory_options::skip_permission_denied,
                ec
            };
            const fs::recursive_directory_iterator endIt{};

            for(; !ec && it != endIt; it.increment(ec))
            {
                const fs::path entryPath{ it->path() };

                if(it->is_directory(ec) && !ec)
                {
                    const std::string dirName{ entryPath.filename().generic_string() };
                    if(dirName == ".git" || dirName == ".hg" || dirName == "__pycache__")
                    {
                        it.disable_recursion_pending();
                        continue;
                    }

#ifndef _WIN32
                    struct stat st{};
                    if(::stat(entryPath.c_str(), &st) == 0)
                    {
                        const PosixInodeKey key{
                            static_cast<uint64_t>(st.st_dev),
                            static_cast<uint64_t>(st.st_ino)
                        };

                        if(!visitedDirs.insert(key).second)
                        {
                            it.disable_recursion_pending();
                            continue;
                        }
                    }
#else
                    std::error_code cEc{};
                    const std::string cDir{ fs::weakly_canonical(entryPath, cEc).generic_string() };
                    if(!cEc && !visitedDirs.insert(cDir).second)
                    {
                        it.disable_recursion_pending();
                        continue;
                    }
#endif
                    continue;
                }

                if(!it->is_regular_file(ec) || ec) continue;

                const uint64_t fSize{ it->file_size(ec) };
                if(ec || fSize == 0ULL || fSize > cfg.m_maxFileBytes)
                {
                    ec.clear();
                    continue;
                }

                const fs::path relFs{ fs::relative(entryPath, rootFsPath, ec) };
                if(ec || relFs.empty())
                {
                    ec.clear();
                    continue;
                }

                const std::string relStr{ relFs.generic_string() };
                if(!cfg.m_excludeGlobs.empty() && matchesAnyGlob(cfg.m_excludeGlobs, relStr)) continue;

                if(!cfg.m_includeGlobs.empty() && !matchesAnyGlob(cfg.m_includeGlobs, relStr)) continue;

                const Language lang{ detectExternalFileLanguage(
                    entryPath,
                    cfg.m_language,
                    cfg.m_includeExtensionless) };

                if(lang == Language::None) continue;

                seenRelPaths.insert(relStr);

                const fs::file_time_type fTime{ it->last_write_time(ec) };
                if(ec)
                {
                    ec.clear();
                    continue;
                }

                const int64_t mtimeNs{ toMtimeNanoseconds(fTime) };

                if(!idx.needsReindex(relStr, mtimeNs, fSize)) continue;

                if(extractor != nullptr)
                {
                    FileSymbols extracted{};
                    if(extractor(entryPath, relStr, lang, mtimeNs, fSize, extracted))
                    {
                        idx.replaceFileSymbols(std::move(extracted));
                        mutated = true;
                    }
                }
            }

            // Prune deleted files from the cached index
            const std::vector<std::string> prevFiles{ idx.getIndexedFilePaths() };
            for(const std::string& prev : prevFiles)
            {
                if(seenRelPaths.find(prev) == seenRelPaths.end())
                {
                    if(idx.removeFile(prev)) mutated = true;
                }
            }

            if(mutated)
            {
                (void)idx.compact();
                (void)idx.saveToFile(managed->m_cacheFile, extractorVersion);
            }

            statuses.push_back(ExternalDepStatus{ .m_path = cfg.m_path, .m_indexedFiles = idx.fileCount(), .m_symbolCount = idx.symbolCount(), .m_indexing = false });
        }

        return statuses;
    }

    std::vector<ExternalSymbolHit> ExternalIndexRegistry::collectAllSymbols(const std::string_view workspaceRootDir) const
    {
        std::vector < std::pair<WorkspaceBinding, std::shared_ptr < ManagedRoot>> > active{};
        {
            std::shared_lock lock{ m_mutex };
            const std::string normDir{ normalizeDirKey(workspaceRootDir) };
            const auto wsIt{ m_workspaceIdByDir.find(normDir) };
            if(wsIt == m_workspaceIdByDir.end()) return {};

            const auto bindIt{ m_bindingsByWorkspace.find(wsIt->second) };
            if(bindIt == m_bindingsByWorkspace.end()) return {};

            for(const WorkspaceBinding& b : bindIt->second)
            {
                const auto rIt{ m_rootsByCanonicalPath.find(b.m_canonicalRoot) };
                if(rIt != m_rootsByCanonicalPath.end() && rIt->second)
                {
                    active.emplace_back(b, rIt->second);
                }
            }
        }

        std::vector<ExternalSymbolHit> out{};
        for(const auto& [binding, managed] : active)
        {
            std::vector<IndexedSymbol> syms{ managed->m_index->getAllSymbols() };
            for(IndexedSymbol& s : syms)
            {
                fs::path full{ s.m_filePath };
                if(full.is_relative())
                {
                    full = (fs::path{ binding.m_canonicalRoot } / full).lexically_normal();
                    s.m_filePath = full.generic_string();
                }

                out.push_back(ExternalSymbolHit{ .m_depName = binding.m_depName, .m_canonicalRoot = binding.m_canonicalRoot, .m_symbol = std::move(s) });
            }
        }
        return out;
    }

    std::vector<ExternalSymbolHit> ExternalIndexRegistry::queryDefinitionsByName(const WorkspaceId wsId, const std::string_view name) const
    {
        std::vector < std::pair<WorkspaceBinding, std::shared_ptr < ManagedRoot>> > active{};
        {
            std::shared_lock lock{ m_mutex };
            const auto bindIt{ m_bindingsByWorkspace.find(wsId) };
            if(bindIt == m_bindingsByWorkspace.end()) return {};

            for(const WorkspaceBinding& b : bindIt->second)
            {
                const auto rIt{ m_rootsByCanonicalPath.find(b.m_canonicalRoot) };
                if(rIt != m_rootsByCanonicalPath.end() && rIt->second)
                {
                    active.emplace_back(b, rIt->second);
                }
            }
        }

        std::vector<ExternalSymbolHit> out{};
        for(const auto& [binding, managed] : active)
        {
            std::vector<IndexedSymbol> defs{ managed->m_index->getDefinitionsByName(name) };
            for(IndexedSymbol& s : defs)
            {
                fs::path full{ s.m_filePath };
                if(full.is_relative())
                {
                    full = (fs::path{ binding.m_canonicalRoot } / full).lexically_normal();
                    s.m_filePath = full.generic_string();
                }

                out.push_back(ExternalSymbolHit{ .m_depName = binding.m_depName, .m_canonicalRoot = binding.m_canonicalRoot, .m_symbol = std::move(s) });
            }
        }
        return out;
    }

    std::vector<ExternalMemberHit> ExternalIndexRegistry::queryMembersOfType(
        const WorkspaceId wsId,
        const std::string_view typeName,
        const bool includeInherited) const
    {
        std::vector < std::pair<WorkspaceBinding, std::shared_ptr < ManagedRoot>> > active{};
        {
            std::shared_lock lock{ m_mutex };
            const auto bindIt{ m_bindingsByWorkspace.find(wsId) };
            if(bindIt == m_bindingsByWorkspace.end()) return {};

            for(const WorkspaceBinding& b : bindIt->second)
            {
                const auto rIt{ m_rootsByCanonicalPath.find(b.m_canonicalRoot) };
                if(rIt != m_rootsByCanonicalPath.end() && rIt->second)
                {
                    active.emplace_back(b, rIt->second);
                }
            }
        }

        std::vector<ExternalMemberHit> out{};
        for(const auto& [binding, managed] : active)
        {
            std::vector<MemberMatch> members{ managed->m_index->getMembersOfType(typeName, includeInherited) };
            for(MemberMatch& mm : members)
            {
                fs::path full{ mm.m_symbol.m_filePath };
                if(full.is_relative())
                {
                    full = (fs::path{ binding.m_canonicalRoot } / full).lexically_normal();
                    mm.m_symbol.m_filePath = full.generic_string();
                }

                out.push_back(ExternalMemberHit{ .m_depName = binding.m_depName, .m_canonicalRoot = binding.m_canonicalRoot, .m_match = std::move(mm) });
            }
        }
        return out;
    }
}