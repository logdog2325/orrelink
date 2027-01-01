// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "UICommon/XDNetplay/SampleTeams.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include "Common/FileUtil.h"
#include "Common/StringUtil.h"

namespace XDNetplay
{
const char* const SAMPLE_TEAMS_THREAD_URL =
    "https://www.smogon.com/forums/threads/adv-orre-colosseum.3698894/post-9380826";

std::vector<SampleTeam> LoadSampleTeams(const std::string& folder)
{
  constexpr std::string_view SUFFIX = ".txt";
  std::vector<SampleTeam> teams;
  std::string index;
  if (!File::ReadFileToString(folder + "index.tsv", index))
    return teams;

  for (std::string& line : SplitString(index, '\n'))
  {
    if (line.ends_with('\r'))
      line.pop_back();
    if (line.empty() || line.front() == '#')
      continue;
    const std::vector<std::string> fields = SplitString(line, '\t');
    if (fields.size() < 4 || !fields[2].ends_with(SUFFIX) ||
        fields[2].find_first_of("/\\:") != std::string::npos)
    {
      continue;
    }
    SampleTeam team;
    if (!File::ReadFileToString(folder + fields[2], team.text))
      continue;
    std::erase(team.text, '\r');
    team.name = fields[2].substr(0, fields[2].size() - SUFFIX.size());
    team.group = fields[1];
    team.author = fields[3];
    if (fields.size() > 4)
      team.source = fields[4];
    teams.push_back(std::move(team));
  }
  return teams;
}

const std::vector<SampleTeam>& GetSampleTeams()
{
  static const std::vector<SampleTeam> s_teams =
      LoadSampleTeams(File::GetSysDirectory() + "XDNetplay/SampleTeams/");
  return s_teams;
}

const SampleTeam* FindSampleTeam(const std::string& name)
{
  const auto& teams = GetSampleTeams();
  const auto it = std::ranges::find(teams, name, &SampleTeam::name);
  return it != teams.end() ? &*it : nullptr;
}
}  // namespace XDNetplay
