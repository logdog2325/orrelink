// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>
#include <vector>

#include "UICommon/XDNetplay/FormatRules.h"

namespace XDNetplay
{
// The sample teams that ship with OrreLink, read only. There is one list per kind of format, so
// that no picker grows long: Sys/XDNetplay/SampleTeams holds the Orre Colosseum teams and its
// subfolders those of the other formats. Each folder has an index.tsv that
// lists its teams in order: order, group, file, author, source link. Its '#' lines on top are
// comments, one of which is the link to the page the teams were collected from. Each file is
// Showdown text. Team names are unique over all lists.
struct SampleTeam
{
  std::string name;
  std::string group;  // "Selected" or "Additional"
  std::string author;
  std::string source;  // where the team was published
  std::string text;
  int format = FormatRules::FORMAT_ORRE_COLOSSEUM;  // the list it is in, see SampleTeamsFormat
};

// The formats that have a list of their own, in the order a picker shows them, Orre Colosseum
// first.
const std::vector<int>& SampleTeamFormats();

// The one of SampleTeamFormats whose list a format key value shows. Without a list of its own,
// Hoenn Unlimited shows Hoenn Stadium's, Hoenn Limited shows Orre Limited's, and every other
// value (unknown ones too) Orre Colosseum's.
int SampleTeamsFormat(int format);

// In the order of index.tsv. A team whose file is missing or oddly named is skipped. `format` is
// only stored in the teams.
std::vector<SampleTeam> LoadSampleTeams(const std::string& folder,
                                        int format = FormatRules::FORMAT_ORRE_COLOSSEUM);

// The first link in the comment lines on top of the folder's index.tsv, or "".
std::string LoadSampleTeamsThread(const std::string& folder);

// The bundled teams of the list for a format key value, read once. Empty when the folder is
// missing.
const std::vector<SampleTeam>& GetSampleTeams(int format);

// Searches every list.
const SampleTeam* FindSampleTeam(const std::string& name);

// Only in the list for that format key value.
const SampleTeam* FindSampleTeam(const std::string& name, int format);

// The forum thread or page the teams of that list were collected from; "" when the list names none.
const char* SampleTeamsThreadUrl(int format);
}  // namespace XDNetplay
