// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "UICommon/XDNetplay/SampleTeams.h"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

#include "Common/FileUtil.h"
#include "Common/StringUtil.h"

namespace XDNetplay
{
namespace
{
constexpr std::string_view INDEX_FILE = "index.tsv";
// Used when the Orre Colosseum index carries no link.
constexpr const char* ORRE_THREAD_URL =
    "https://www.smogon.com/forums/threads/adv-orre-colosseum.3698894/post-9380826";

struct SampleList
{
  int format;
  const char* folder;  // below Sys/XDNetplay/SampleTeams/
};
constexpr std::array<SampleList, 9> LISTS{{
    {FormatRules::FORMAT_ORRE_COLOSSEUM, ""},
    {FormatRules::FORMAT_ORRE_UNLIMITED, "OrreUnlimited/"},
    {FormatRules::FORMAT_ORRE_LIMITED, "OrreLimited/"},
    {FormatRules::FORMAT_HOENN_STADIUM, "HoennStadium/"},
    {FormatRules::FORMAT_REALGAM, "Realgam/"},
    {FormatRules::FORMAT_PYRITE, "Pyrite/"},
    {FormatRules::FORMAT_PHENAC, "Phenac/"},
    {FormatRules::FORMAT_DOUBLES_OU, "DoublesOU/"},
    {FormatRules::FORMAT_OU, "OU/"},
}};

size_t ListIndex(int format)
{
  // No teams of their own were found for these two. The nearest list that their rules allow.
  if (format == FormatRules::FORMAT_HOENN_UNLIMITED)
    format = FormatRules::FORMAT_HOENN_STADIUM;
  else if (format == FormatRules::FORMAT_HOENN_LIMITED)
    format = FormatRules::FORMAT_ORRE_LIMITED;
  for (size_t i = 1; i < LISTS.size(); ++i)
  {
    if (LISTS[i].format == format)
      return i;
  }
  return 0;
}

struct Bundled
{
  std::array<std::vector<SampleTeam>, LISTS.size()> teams;
  std::array<std::string, LISTS.size()> threads;
};

// Read on first use. A function-local static, so two threads asking at once read it once.
const Bundled& GetBundled()
{
  static const Bundled s_bundled = [] {
    Bundled bundled;
    const std::string root = File::GetSysDirectory() + "XDNetplay/SampleTeams/";
    for (size_t i = 0; i < LISTS.size(); ++i)
    {
      const std::string folder = root + LISTS[i].folder;
      bundled.teams[i] = LoadSampleTeams(folder, LISTS[i].format);
      bundled.threads[i] = LoadSampleTeamsThread(folder);
    }
    if (bundled.threads[0].empty())
      bundled.threads[0] = ORRE_THREAD_URL;
    return bundled;
  }();
  return s_bundled;
}
}  // namespace

const std::vector<int>& SampleTeamFormats()
{
  static const std::vector<int> s_formats = [] {
    std::vector<int> formats;
    for (const SampleList& list : LISTS)
      formats.push_back(list.format);
    return formats;
  }();
  return s_formats;
}

int SampleTeamsFormat(int format)
{
  return LISTS[ListIndex(format)].format;
}

std::vector<SampleTeam> LoadSampleTeams(const std::string& folder, int format)
{
  constexpr std::string_view SUFFIX = ".txt";
  std::vector<SampleTeam> teams;
  std::string index;
  if (!File::ReadFileToString(folder + std::string(INDEX_FILE), index))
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
    team.format = format;
    teams.push_back(std::move(team));
  }
  return teams;
}

std::string LoadSampleTeamsThread(const std::string& folder)
{
  std::string index;
  if (!File::ReadFileToString(folder + std::string(INDEX_FILE), index))
    return {};
  for (const std::string& line : SplitString(index, '\n'))
  {
    // Only the comment lines on top; a team's own link is not the thread.
    if (!line.starts_with('#'))
      break;
    const size_t start = line.find("https://");
    if (start == std::string::npos)
      continue;
    const size_t end = line.find_first_of(" \t\r", start);
    return line.substr(start, end == std::string::npos ? end : end - start);
  }
  return {};
}

const std::vector<SampleTeam>& GetSampleTeams(int format)
{
  return GetBundled().teams[ListIndex(format)];
}

const SampleTeam* FindSampleTeam(const std::string& name)
{
  for (const std::vector<SampleTeam>& teams : GetBundled().teams)
  {
    const auto it = std::ranges::find(teams, name, &SampleTeam::name);
    if (it != teams.end())
      return &*it;
  }
  return nullptr;
}

const SampleTeam* FindSampleTeam(const std::string& name, int format)
{
  const std::vector<SampleTeam>& teams = GetSampleTeams(format);
  const auto it = std::ranges::find(teams, name, &SampleTeam::name);
  return it != teams.end() ? &*it : nullptr;
}

const char* SampleTeamsThreadUrl(int format)
{
  return GetBundled().threads[ListIndex(format)].c_str();
}
}  // namespace XDNetplay
