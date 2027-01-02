/// @file
/// @brief Sources of modules as a REPL session read them first.

#include "module_snapshot.hpp"

#include "tulia/module/module_graph.hpp"

#include <utility>

namespace tulia::driver {

ModuleSnapshot::Module::Module(std::filesystem::path dir, const std::vector<ParsedFile>& files,
                               bool foreign)
    : directory_(std::move(dir)), is_foreign_(foreign) {
  files_.reserve(files.size());
  for (const ParsedFile& file : files)
    files_.push_back({{file.text->file_id(), file}});
}

ParsedFile ModuleSnapshot::Module::file(std::size_t index, std::uint32_t file_id,
                                        diag::DiagnosticEngine& diag, support::Logger* logger) {
  auto& versions = files_.at(index);
  if (const auto known = versions.find(file_id); known != versions.end())
    return known->second;
  const source::SourceBuffer& text = *versions.begin()->second.text;
  auto parsed =
      parse_text(std::string(text.name()), std::string(text.content()), file_id, diag, logger);
  return versions.emplace(file_id, std::move(parsed)).first->second;
}

std::optional<ChangedModule>
ModuleSnapshot::Module::compare_with_disk(std::string_view name) const {
  const auto now = module::discover_module_files(directory_);
  if (!now || now->empty())
    return ChangedModule{.name = std::string(name), .is_gone = true};
  const ChangedModule changed{.name = std::string(name)};
  if (now->size() != files_.size())
    return changed;
  for (std::size_t i = 0; i < files_.size(); ++i) {
    const source::SourceBuffer& kept = *files_[i].begin()->second.text;
    const std::string path = (*now)[i].string();
    if (path != kept.name())
      return changed;
    if (const auto text = read_file_contents(path); !text || *text != kept.content())
      return changed;
  }
  return std::nullopt;
}

ModuleSnapshot::Module* ModuleSnapshot::find(std::string_view name) const {
  const auto found = modules_.find(name);
  return found == modules_.end() ? nullptr : found->second.get();
}

void ModuleSnapshot::keep(std::string name, Module module) {
  modules_.insert_or_assign(std::move(name), std::make_shared<Module>(std::move(module)));
}

std::vector<ChangedModule> ModuleSnapshot::changed_modules() const {
  std::vector<ChangedModule> changed;
  for (const auto& [name, module] : modules_) {
    if (name.starts_with("std/"))
      continue;
    if (auto difference = module->compare_with_disk(name))
      changed.push_back(*std::move(difference));
  }
  return changed;
}

} // namespace tulia::driver
