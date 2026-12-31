// ps5fwdgen - The single compilation unit for the vendored dr_flac.
// Copyright (C) 2026 heydemoura
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Files are read into memory and decoded from there, so stdio is left out.

#define DR_FLAC_IMPLEMENTATION 1
#include "flac.h"
