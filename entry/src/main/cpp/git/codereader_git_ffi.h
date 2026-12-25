/*
 * codereader_git_ffi.h — CodeReader POC-07 Pure-Offline Read-Only Git Engine C ABI.
 *
 * Target build : aarch64-unknown-linux-ohos (HarmonyOS arm64-v8a, musl libc).
 * Library      : libcodereader_git_ffi.so (cdylib, unversioned SONAME = "libcodereader_git_ffi.so").
 * Engine       : gitoxide (gix) — MIT / Apache-2.0 dual-licensed, 0 GPL/AGPL, 0 network features.
 * Coverage     : Phase 1 (Tier 1 Repo/Log + Tier 2 Unified Diff & Working Tree Status)
 *                + Phase 2 (Tier 3 Historical Read-Only Blob Snapshot & Line-Level Blame).
 *
 * Memory Ownership Contract:
 *   Every function returning `char *` allocates a NUL-terminated UTF-8 JSON string on the Rust heap.
 *   The caller MUST release every non-NULL return value via `cr_git_free_string(ptr)`.
 *   All input `const char *` arguments are borrowed read-only for the duration of the call.
 *   Pass NULL or "" for optional string arguments where documented.
 *
 * Physical Read-Only Guarantee:
 *   NO function in this ABI ever creates, modifies, locks, or deletes any file in `root_path`
 *   or `root_path/.git`. All queries run strictly read-only.
 */
#ifndef CODEREADER_GIT_FFI_H
#define CODEREADER_GIT_FFI_H

#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#define CR_GIT_FFI_EXPORT __attribute__((visibility("default")))
#else
#define CR_GIT_FFI_EXPORT
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define CR_GIT_FFI_ABI_VERSION 1U

/* Returns CR_GIT_FFI_ABI_VERSION (1). */
CR_GIT_FFI_EXPORT uint32_t cr_git_ffi_abi_version(void);

/* Releases a UTF-8 JSON string returned by any cr_git_* function. Safe to call with NULL. */
CR_GIT_FFI_EXPORT void cr_git_free_string(char *ptr);

/*
 * [Tier 1] Inspect whether `root_path` is (or contains) a readable Git repository and list refs.
 *
 * JSON schema:
 * {
 *   "ok": bool,
 *   "isGitRepo": bool,
 *   "headRef": string,          // e.g. "refs/heads/main" or "HEAD" when detached
 *   "headBranch": string,       // short branch name e.g. "main", "" if detached
 *   "headOid": string,          // full 40-char hex commit OID, "" if unborn repo
 *   "headShortOid": string,     // 7-char short OID
 *   "isDetached": bool,
 *   "isUnborn": bool,
 *   "isBare": bool,
 *   "branches": [ { "name": string, "fullRef": string, "oid": string, "shortOid": string, "isHead": bool } ],
 *   "tags":     [ { "name": string, "fullRef": string, "oid": string, "shortOid": string } ],
 *   "errorMessage"?: string
 * }
 */
CR_GIT_FFI_EXPORT char *cr_git_inspect_repo(const char *root_path);

/*
 * [Tier 1] Paginated commit history traversal (repo-wide or filtered to a single relative file path).
 *
 * Parameters:
 *   root_path             Project root directory path (must contain .git).
 *   ref_or_oid            Optional starting ref or commit OID (NULL/"" => HEAD).
 *   rel_file_path_or_null Optional project-relative POSIX path (NULL/"" => full repo history).
 *   skip                  Number of matching commits to skip (pagination offset).
 *   limit                 Max commits to return (clamped internally to [1, 500], default 50).
 *
 * JSON schema:
 * {
 *   "ok": bool,
 *   "hasMore": bool,
 *   "commits": [
 *     {
 *       "oid": string,
 *       "shortOid": string,
 *       "authorName": string,
 *       "authorEmail": string,
 *       "authorTimeSec": int64,
 *       "committerName": string,
 *       "committerTimeSec": int64,
 *       "summary": string,       // first line of commit message
 *       "message": string,       // full commit message
 *       "parentOids": [ string ]
 *     }
 *   ],
 *   "errorMessage"?: string
 * }
 */
CR_GIT_FFI_EXPORT char *cr_git_list_commits(const char *root_path,
                                            const char *ref_or_oid,
                                            const char *rel_file_path_or_null,
                                            uint32_t skip,
                                            uint32_t limit);

/*
 * [Tier 1 / Tier 2] Get full commit metadata + changed files list with line add/del stats
 * compared against its first parent (or empty tree for root commits).
 *
 * JSON schema:
 * {
 *   "ok": bool,
 *   "commit": { ... same fields as cr_git_list_commits item ... },
 *   "files": [
 *     {
 *       "path": string,          // new/current relative path
 *       "oldPath": string,       // previous relative path (non-empty for renames, else same as path)
 *       "status": "A"|"M"|"D"|"R"|"T",
 *       "additions": uint32,
 *       "deletions": uint32,
 *       "isBinary": bool
 *     }
 *   ],
 *   "totalAdditions": uint32,
 *   "totalDeletions": uint32,
 *   "errorMessage"?: string
 * }
 */
CR_GIT_FFI_EXPORT char *cr_git_get_commit_detail(const char *root_path,
                                                 const char *commit_oid);

/*
 * [Tier 2] Compute Unified Diff + inline character/word highlights for a single file in a commit
 * (vs its first parent, or empty blob for root commits).
 *
 * Parameters:
 *   context_lines  Context lines around each hunk (default 3 when 0 or > 20).
 *
 * JSON schema:
 * {
 *   "ok": bool,
 *   "path": string,
 *   "oldPath": string,
 *   "status": "A"|"M"|"D"|"R"|"T",
 *   "oldOid": string,
 *   "newOid": string,
 *   "isBinary": bool,
 *   "truncated": bool,
 *   "additions": uint32,
 *   "deletions": uint32,
 *   "hunks": [
 *     {
 *       "header": string,        // e.g. "@@ -10,6 +10,8 @@"
 *       "oldStart": uint32,
 *       "oldCount": uint32,
 *       "newStart": uint32,
 *       "newCount": uint32,
 *       "lines": [
 *         {
 *           "kind": " "|"+"|"-",
 *           "oldLine": uint32,   // 1-based, 0 if added
 *           "newLine": uint32,   // 1-based, 0 if deleted
 *           "text": string,      // line text without trailing CR/LF
 *           "inlineSpans": [ { "startCol": uint32, "endCol": uint32 } ]
 *         }
 *       ]
 *     }
 *   ],
 *   "errorMessage"?: string
 * }
 */
CR_GIT_FFI_EXPORT char *cr_git_diff_commit_file(const char *root_path,
                                                const char *commit_oid,
                                                const char *rel_path,
                                                uint32_t context_lines);

/*
 * [Tier 2] Compare two arbitrary refs or commit OIDs (`base_ref_or_oid` -> `target_ref_or_oid`).
 * - When `rel_path_or_null` is NULL or "": returns changed file summary list (same `files`,
 *   `totalAdditions`, `totalDeletions` shape as `cr_git_get_commit_detail`).
 * - When `rel_path_or_null` is non-empty: returns Unified Diff hunks (same shape as
 *   `cr_git_diff_commit_file`).
 */
CR_GIT_FFI_EXPORT char *cr_git_diff_refs(const char *root_path,
                                         const char *base_ref_or_oid,
                                         const char *target_ref_or_oid,
                                         const char *rel_path_or_null,
                                         uint32_t context_lines);

/*
 * [Tier 2] Read-only Working Tree vs HEAD status scan (never writes .git/index).
 *
 * Parameters:
 *   max_entries  Maximum entries returned (clamped to [1, 10000], default 2000).
 *
 * JSON schema:
 * {
 *   "ok": bool,
 *   "headOid": string,
 *   "truncated": bool,
 *   "entries": [
 *     {
 *       "path": string,
 *       "status": "M"|"A"|"D"|"U"|"R",   // U = untracked
 *       "staged": bool,
 *       "unstaged": bool
 *     }
 *   ],
 *   "errorMessage"?: string
 * }
 */
CR_GIT_FFI_EXPORT char *cr_git_working_tree_status(const char *root_path,
                                                   uint32_t max_entries);

/*
 * [Tier 2] Diff a single working-tree file against HEAD (produces both Unified Diff hunks AND
 * compact gutter change markers for CodeDisplayCanvas).
 *
 * JSON schema:
 * {
 *   "ok": bool,
 *   "path": string,
 *   "status": " "|"M"|"A"|"D"|"U",
 *   "isBinary": bool,
 *   "additions": uint32,
 *   "deletions": uint32,
 *   "gutterMarkers": [
 *     { "kind": "ADD"|"MOD"|"DEL", "startLine": uint32, "endLine": uint32 }
 *   ],
 *   "hunks": [ ... same hunk shape as cr_git_diff_commit_file ... ],
 *   "errorMessage"?: string
 * }
 */
CR_GIT_FFI_EXPORT char *cr_git_diff_working_file(const char *root_path,
                                                 const char *rel_path,
                                                 uint32_t context_lines);

/*
 * [Tier 3] Read a file's exact historical content at `commit_oid` strictly in memory (read-only).
 *
 * Parameters:
 *   max_bytes  Hard byte cap to protect mobile RAM (default 10 MiB if 0).
 *
 * JSON schema:
 * {
 *   "ok": bool,
 *   "exists": bool,
 *   "isBinary": bool,
 *   "oversize": bool,
 *   "sizeBytes": uint64,
 *   "oid": string,
 *   "contentUtf8": string,
 *   "errorMessage"?: string
 * }
 */
CR_GIT_FFI_EXPORT char *cr_git_read_blob_at_commit(const char *root_path,
                                                   const char *commit_oid,
                                                   const char *rel_path,
                                                   uint64_t max_bytes);

/*
 * [Tier 3] Compute line-level Git Blame (hunk-compressed ranges) for `rel_path` at `rev_or_null`
 * (NULL/"" => HEAD).
 *
 * Parameters:
 *   max_commits  Optional traversal depth guard for massive histories (0 => default 2000).
 *
 * JSON schema:
 * {
 *   "ok": bool,
 *   "path": string,
 *   "revOid": string,
 *   "totalLines": uint32,
 *   "ranges": [
 *     {
 *       "startLine": uint32,     // 1-based line in target file
 *       "lineCount": uint32,
 *       "origStartLine": uint32, // 1-based line in originating commit
 *       "oid": string,
 *       "shortOid": string,
 *       "authorName": string,
 *       "authorEmail": string,
 *       "authorTimeSec": int64,
 *       "summary": string
 *     }
 *   ],
 *   "errorMessage"?: string
 * }
 */
CR_GIT_FFI_EXPORT char *cr_git_blame_file(const char *root_path,
                                          const char *rev_or_null,
                                          const char *rel_path,
                                          uint32_t max_commits);

#ifdef __cplusplus
}
#endif

#endif /* CODEREADER_GIT_FFI_H */
