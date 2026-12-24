#ifndef CODEREADER_SEMANTIC_COMPILE_COMMANDS_DB_H
#define CODEREADER_SEMANTIC_COMPILE_COMMANDS_DB_H

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace codereader::semantic {

struct CompileCommandEntry {
    std::string rel_path;         // normalized project-relative path
    std::string directory;        // remapped directory inside root_path
    std::vector<std::string> args; // cleaned frontend flags (no -o/-c/-MD/-MF/-save-temps)
    std::vector<std::string> include_dirs; // resolved include search directories
    std::vector<std::string> defines;      // -D macro definitions (NAME or NAME=VAL)
    bool is_cpp = false;
};

class CompileCommandsDb {
public:
    // Strictly read-only load of <root_path>/compile_commands.json (if present) +
    // discovery of project-local header directories for heuristic fallback.
    void LoadReadOnly(const std::string& root_path, const std::string& files_dir);

    bool HasCompileCommands() const { return has_compile_commands_; }
    const std::string& DetectedForeignPrefix() const { return detected_foreign_prefix_; }
    const std::string& RootPath() const { return root_path_; }
    const std::string& ClangResourceDir() const { return clang_resource_dir_; }

    // Build sanitized clang invocation arguments for a project-relative C/C++ file.
    // Never includes output/depfile flags; appends -resource-dir/-isystem if resource headers exist.
    std::vector<std::string> BuildClangArgsForFile(
        const std::string& rel_path,
        bool treat_as_cpp,
        bool* out_used_compile_commands = nullptr) const;

    // Resolve an #include target ("foo.h" or <sub/bar.hpp>) strictly inside root_path.
    // Returns true and sets out_rel_path if found inside project; returns false if external/missing.
    bool ResolveProjectInclude(
        const std::string& from_rel_path,
        const std::string& include_spelling,
        bool is_angled,
        std::string& out_rel_path) const;

    // Check whether an angled include is a known standard C/C++/POSIX header.
    static bool IsStandardSystemHeader(const std::string& include_spelling);

    // Expose discovered heuristic include directories (project-relative or absolute inside root_path).
    const std::vector<std::string>& HeuristicIncludeDirs() const { return heuristic_include_dirs_; }

private:
    std::string RemapPathToProject(const std::string& raw_path, const std::string& entry_dir) const;
    static std::vector<std::string> SplitShellCommand(const std::string& cmd);
    static void SanitizeCompilerArgs(
        const std::vector<std::string>& raw_args,
        const std::string& entry_dir,
        const std::string& foreign_prefix,
        const std::string& root_path,
        std::vector<std::string>& out_args,
        std::vector<std::string>& out_include_dirs,
        std::vector<std::string>& out_defines,
        bool& out_is_cpp);

    std::string root_path_;
    std::string clang_resource_dir_;
    std::string detected_foreign_prefix_;
    bool has_compile_commands_ = false;

    std::unordered_map<std::string, CompileCommandEntry> entries_by_rel_;
    std::vector<std::string> heuristic_include_dirs_; // absolute dirs strictly under root_path_
};

} // namespace codereader::semantic

#endif // CODEREADER_SEMANTIC_COMPILE_COMMANDS_DB_H
