// Copyright 2026 Dolphin Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>

#include <QString>

class QComboBox;
class QLabel;

// Battle Style dropdowns (trainer model, battle music, battle location), built
// from BattleCustomizer's tables. Shared by the launcher's Battle Style group
// and the netplay room's host dialogs, so both always list the same entries
// with the same labels.
namespace XDNetplay::StyleCombo
{
enum class Table
{
  Model,
  Music,
  Venue,
};

// Fills combo: "Game default" (item data 0) first, then every entry of the
// table with its id as item data. Music and location lists get a separator
// where the experimental tier starts. Labels:
//  - music and locations: "(untested)" for the experimental tier;
//  - locations whose terrain changes Nature Power, Camouflage and Secret Power
//    say so;
//  - models carry no tier wording, only "(no portrait)" when the disc has no
//    pre-rendered bust for the pick.
void Populate(QComboBox* combo, Table table);

// Selects the entry whose item data is id; an id the combo does not carry
// lands on index 0, "Game default". The combo's signals are blocked while it
// does, so a persist-on-change connection does not fire for a prefill.
void SelectId(QComboBox* combo, int id);

// Trainer faces from the player's own XD disc: one beside each name in the list, and the
// highlighted one large in `preview`, which is created with MakeFacePreview. Without a readable
// disc both stay empty. May be called again when the disc changes.
void ShowFaces(QComboBox* combo, QLabel* preview, const std::string& disc_path);
QLabel* MakeFacePreview(int width = 200);
}  // namespace XDNetplay::StyleCombo
