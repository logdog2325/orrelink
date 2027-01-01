// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>
#include <vector>

namespace XDNetplay
{
// The sample teams that ship with OrreLink (Sys/XDNetplay/SampleTeams), read only. index.tsv
// lists them in order: order, group, file, author, source link. Each file is Showdown text.
struct SampleTeam
{
  std::string name;
  std::string group;  // "Selected" or "Additional"
  std::string author;
  std::string source;  // the author's pokepast.es link
  std::string text;
};

// The forum thread the teams were collected in.
extern const char* const SAMPLE_TEAMS_THREAD_URL;

// In the order of index.tsv. A team whose file is missing or oddly named is skipped.
std::vector<SampleTeam> LoadSampleTeams(const std::string& folder);

// The bundled teams, read once.
const std::vector<SampleTeam>& GetSampleTeams();
const SampleTeam* FindSampleTeam(const std::string& name);
}  // namespace XDNetplay
