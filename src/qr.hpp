/* Watch Together - QR codes for the join link. SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <string_view>

namespace wt
{
constexpr int qr_size = 29; // always version 3
// Fills size x size cells (true = dark). Holds up to 53 bytes, plenty for a link.
bool make_qr(std::string_view text, bool (&cells)[qr_size][qr_size]) noexcept;
} // namespace wt
