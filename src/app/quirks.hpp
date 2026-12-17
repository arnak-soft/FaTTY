#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace fatty {

struct QuirkInfo {
  std::string_view id;
  std::string_view title;
  std::string_view how;
};

const std::vector<QuirkInfo>& quirk_catalog();

bool version_looks_dirty(std::string_view version);
std::string whats_new_notes_for_build(std::string_view notes, std::string_view version);

/// true с вероятностью примерно 1/n (n >= 1).
bool quirk_chance(int one_in_n);

std::string maybe_joke_ready_status(std::string_view status, int ok_runs);
std::string queue_quirk_suffix(std::size_t queue_size);

std::string_view about_ascii_tty();
std::string_view todo_empty_quirk_hint();
std::string_view connection_ok_quirk_status();
std::string_view milestone_100_message();
std::string_view exit_quirk_confirm();
std::string_view title_quirk_a();
std::string_view title_quirk_b();

}  // namespace fatty
