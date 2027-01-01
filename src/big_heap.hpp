/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

namespace wt
{
void big_heap_open();   // first thing in main, before any thread
void big_heap_probe();  // logs what the console's own malloc can give
void big_heap_report(); // logs how much is in use
} // namespace wt
