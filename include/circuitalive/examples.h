/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <kicommon.h>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

class wxMenu;
class wxWindow;

namespace CIRCUITALIVE
{
struct EXAMPLE_PROJECT
{
    std::string id, area, title, description;
    std::filesystem::path project, schematic, readme;
    bool externalAccess = false;
    bool diagnostic = false;
};

KICOMMON_API std::filesystem::path ExamplesDirectory();
KICOMMON_API std::vector<EXAMPLE_PROJECT> LoadExamples(
        const std::filesystem::path&, const std::string& language = "en" );
/// Opening is explicit; this menu never starts a simulation or an external script.
KICOMMON_API wxMenu* CreateExamplesMenu( wxWindow*,
        std::function<void( const EXAMPLE_PROJECT& )>,
        const std::filesystem::path& directory = {} );
}
