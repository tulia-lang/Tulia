/// @file
/// @brief The help of `tulia` and of each command, made from command_table.hpp.

#include "command_table.hpp"

#include "tulia/codegen/target_cpu.hpp"
#include "tulia/driver/driver.hpp"
#include "tulia/support/format.hpp"

#include <algorithm>
#include <optional>

namespace tulia::driver {

namespace {

/// @brief Writes one entry of a list: a head, and its text in a column that is wrapped at 80
///        characters.
/// @param out Destination.
/// @param head What is described.
/// @param text Its description.
void print_entry(std::ostream& out, std::string_view head, std::string_view text) {
  constexpr std::size_t kColumn = 28;
  constexpr std::size_t kWidth = 80;
  out << "  " << head;
  std::size_t at = 2 + head.size();
  if (at >= kColumn - 1) {
    out << '\n';
    at = 0;
  }
  bool first = true;
  while (!text.empty()) {
    const std::size_t room = kWidth - kColumn;
    std::size_t cut = text.size();
    if (cut > room) {
      cut = text.rfind(' ', room);
      if (cut == std::string_view::npos)
        cut = room;
    }
    out << std::string(first ? kColumn - at : kColumn, ' ') << text.substr(0, cut) << '\n';
    text.remove_prefix(std::min(text.size(), cut + 1));
    first = false;
  }
}

/// @brief Writes a paragraph wrapped at 80 characters.
/// @param out Destination.
/// @param text The paragraph.
void print_paragraph(std::ostream& out, std::string_view text) {
  constexpr std::size_t kWidth = 80;
  while (!text.empty()) {
    std::size_t cut = text.size();
    if (cut > kWidth) {
      cut = text.rfind(' ', kWidth);
      if (cut == std::string_view::npos)
        cut = kWidth;
    }
    out << text.substr(0, cut) << '\n';
    text.remove_prefix(std::min(text.size(), cut + 1));
  }
}

/// @brief Writes the options that a command takes.
/// @param out Destination.
/// @param commands The command, or `kAll` for those that every command takes.
void print_options(std::ostream& out, Commands commands) {
  for (const OptionInfo& o : kOptions) {
    if (commands == kAll ? o.commands != kAll : (o.commands & commands) == 0)
      continue;
    std::string head(o.name);
    if (o.name == "-O")
      head = "-O0 | -O1 | -O2 | -O3";
    else if (o.name == "--count")
      head += "[=alloc,region,coro]";
    else if (!o.value.empty())
      head += (o.name == "-o" ? " " : "=") + std::string(o.value);
    print_entry(out, head, o.help);
  }
}

} // namespace

void print_usage(std::ostream& out, std::optional<Command> topic) {
  if (topic && *topic != Command::Version) {
    const CommandInfo& c = info(*topic);
    out << "Usage: tulia " << c.name << " [options] " << c.args << "\n\n" << c.summary << ".\n";
    if (!c.details.empty())
      print_paragraph(out, c.details);
    out << "\nOptions:\n";
    print_options(out, bit(*topic));
    if (topic == Command::Run || topic == Command::Check || topic == Command::Build)
      out << "\nA file named '-' is read from standard input.\n";
    return;
  }
  out << "Usage: tulia <command> [options] [files]\n\nCommands:\n";
  for (const CommandInfo& c : kCommands)
    print_entry(out, support::format("{} {}", c.name, c.args), c.summary);
  out << "\nOptions of every command:\n";
  print_options(out, kAll);
  print_entry(out, "--version, -vV",
              "Show the version of tulia (--verbose or -vV for commit and host)");
  out << "\n'tulia help <command>' shows the options of a command.\n";
}

VersionInfo build_version_info() {
  static const std::string kHost = codegen::target_triple();
  return VersionInfo{
      .version = TULIA_VERSION,
      .commit = TULIA_GIT_COMMIT,
      .commit_date = TULIA_GIT_DATE,
      .host = kHost,
      .dirty = TULIA_GIT_DIRTY != 0,
      .tagged_release = TULIA_GIT_IS_TAGGED_RELEASE != 0,
  };
}

std::string format_version_text(const VersionInfo& info, bool verbose) {
  std::string summary;
  const bool known_commit = !info.commit.empty() && info.commit != "unknown";
  if (info.tagged_release && !info.dirty) {
    summary = support::format("tulia {}", info.version);
  } else {
    const std::string_view short_sha =
        known_commit ? info.commit.substr(0, std::min<std::size_t>(8, info.commit.size()))
                     : std::string_view("unknown");
    summary =
        support::format("tulia {} ({}{})", info.version, short_sha, info.dirty ? "+modified" : "");
  }
  if (!verbose)
    return summary;
  std::string out = support::format(
      "{}\nrelease: {}\ncommit-hash: {}\ncommit-date: {}\nhost: {}", summary, info.version,
      known_commit ? info.commit : std::string_view("unknown"),
      info.commit_date.empty() ? std::string_view("unknown") : info.commit_date, info.host);
  if (info.dirty)
    out += "\nmodified: true";
  return out;
}

std::string version_text(bool verbose) {
  return format_version_text(build_version_info(), verbose);
}

} // namespace tulia::driver
