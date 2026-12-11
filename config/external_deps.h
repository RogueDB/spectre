#ifndef CONFIG_EXTERNAL_DEPS_H
#define CONFIG_EXTERNAL_DEPS_H

#include <string>
#include <string_view>
#include <vector>

#include "protocol/types.h"

namespace rogue
{
    [[nodiscard]] std::string externalDepsConfigPath(std::string_view workspaceDir);

    [[nodiscard]] std::vector<ExternalDepRoot> loadExternalDepsToml(std::string_view workspaceDir);

    bool saveExternalDepsToml(std::string_view workspaceDir, const std::vector<ExternalDepRoot>& roots);

    [[nodiscard]] ExternalDepRoot makeDefaultExternalDepRoot(std::string_view workspaceDir, std::string_view chosenDir);
}

#endif // CONFIG_EXTERNAL_DEPS_H