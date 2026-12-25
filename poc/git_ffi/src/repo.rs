use std::path::{Component, Path};

use gix::bstr::ByteSlice;
use gix::object::tree::diff::ChangeDetached;
use gix::object::tree::{EntryKind, EntryMode};

use crate::diff::{compute_diff_stats, compute_unified_diff, is_binary_bytes};
use crate::types::{
    BranchInfo, ChangedFileSummary, CommitDetailResponse, CommitInfo, DiffFileResponse,
    DiffRefsSummaryResponse, InspectRepoResponse, ListCommitsResponse, ReadBlobResponse, TagInfo,
};

const DEFAULT_MAX_BLOB_BYTES: u64 = 10 * 1024 * 1024;

/// Opens a Git repository strictly read-only and isolated from global user config.
pub fn open_repo(root_path: &str) -> Result<gix::Repository, String> {
    if root_path.is_empty() {
        return Err("root_path must not be empty".to_string());
    }
    let path = Path::new(root_path);
    if !path.exists() {
        return Err(format!("path does not exist: {root_path}"));
    }
    if !path.is_dir() {
        return Err(format!("path is not a directory: {root_path}"));
    }
    gix::open_opts(path, gix::open::Options::isolated())
        .map_err(|e| format!("failed to open git repository at '{root_path}': {e}"))
}

/// Validates and normalizes a project-relative POSIX path, rejecting traversal or absolute paths.
pub fn sanitize_rel_path(rel_path: &str) -> Result<String, String> {
    if rel_path.is_empty() {
        return Err("rel_path must not be empty".to_string());
    }
    if rel_path.contains('\0') {
        return Err("rel_path contains NUL byte".to_string());
    }
    if rel_path.starts_with('/') || rel_path.starts_with('\\') {
        return Err(format!("rel_path must be relative: '{rel_path}'"));
    }
    if rel_path.contains('\\') {
        return Err(format!("rel_path must use POSIX '/' separators: '{rel_path}'"));
    }
    let bytes = rel_path.as_bytes();
    if bytes.len() >= 2 && bytes[1] == b':' && bytes[0].is_ascii_alphabetic() {
        return Err(format!("rel_path must not contain drive prefix: '{rel_path}'"));
    }

    let mut parts = Vec::new();
    for comp in Path::new(rel_path).components() {
        match comp {
            Component::Normal(seg) => {
                let s = seg
                    .to_str()
                    .ok_or_else(|| "rel_path contains non-UTF-8 component".to_string())?;
                if s.is_empty() {
                    continue;
                }
                parts.push(s);
            }
            Component::CurDir => {
                return Err(format!("rel_path must not contain '.' segment: '{rel_path}'"));
            }
            Component::ParentDir => {
                return Err(format!("rel_path must not contain '..' segment: '{rel_path}'"));
            }
            Component::RootDir | Component::Prefix(_) => {
                return Err(format!("rel_path must be relative: '{rel_path}'"));
            }
        }
    }

    if parts.is_empty() {
        return Err("rel_path must not be empty".to_string());
    }
    Ok(parts.join("/"))
}

pub fn short_oid(oid: &str) -> String {
    oid.chars().take(7).collect()
}

pub fn is_blob_like(mode: EntryMode) -> bool {
    matches!(
        mode.kind(),
        EntryKind::Blob | EntryKind::BlobExecutable | EntryKind::Link
    )
}

/// Resolves an optional ref/OID string (empty/None => HEAD) to a commit `ObjectId`.
/// Returns `Ok(None)` only when resolving HEAD in an unborn repository.
pub fn resolve_commit_oid(
    repo: &gix::Repository,
    spec: Option<&str>,
) -> Result<Option<gix::ObjectId>, String> {
    match spec.map(str::trim).filter(|s| !s.is_empty()) {
        None => {
            let head = repo
                .head()
                .map_err(|e| format!("failed to read HEAD: {e}"))?;
            if head.is_unborn() {
                return Ok(None);
            }
            let id = head
                .into_peeled_id()
                .map_err(|e| format!("failed to peel HEAD: {e}"))?;
            Ok(Some(id.detach()))
        }
        Some(rev) => {
            let id = repo
                .rev_parse_single(rev.as_bytes().as_bstr())
                .map_err(|e| format!("failed to resolve revision '{rev}': {e}"))?;
            let commit = id
                .object()
                .map_err(|e| format!("failed to read object for '{rev}': {e}"))?
                .peel_to_commit()
                .map_err(|e| format!("revision '{rev}' does not resolve to a commit: {e}"))?;
            Ok(Some(commit.id().detach()))
        }
    }
}

pub fn commit_to_info(commit: &gix::Commit<'_>) -> Result<CommitInfo, String> {
    let oid = commit.id().to_string();
    let short = short_oid(&oid);
    let author = commit
        .author()
        .map_err(|e| format!("failed to parse commit author: {e}"))?;
    let committer = commit
        .committer()
        .map_err(|e| format!("failed to parse commit committer: {e}"))?;

    let author_name = author.name.to_str_lossy().into_owned();
    let author_email = author.email.to_str_lossy().into_owned();
    let author_time_sec = author.time().map(|t| t.seconds).unwrap_or(0);

    let committer_name = committer.name.to_str_lossy().into_owned();
    let committer_time_sec = committer.time().map(|t| t.seconds).unwrap_or(0);

    let raw_message = commit.message_raw_sloppy().to_str_lossy();
    let message = raw_message.trim_end_matches(&['\r', '\n'][..]).to_string();
    let summary = message.lines().next().unwrap_or("").to_string();
    let parent_oids = commit.parent_ids().map(|id| id.to_string()).collect();

    Ok(CommitInfo {
        oid,
        short_oid: short,
        author_name,
        author_email,
        author_time_sec,
        committer_name,
        committer_time_sec,
        summary,
        message,
        parent_oids,
    })
}

pub fn inspect_repo(root_path: &str) -> Result<InspectRepoResponse, String> {
    if root_path.is_empty() {
        return Err("root_path must not be empty".to_string());
    }
    let path = Path::new(root_path);
    if !path.exists() || !path.is_dir() {
        return Err(format!("directory does not exist: '{root_path}'"));
    }

    let repo = match gix::open_opts(path, gix::open::Options::isolated()) {
        Ok(r) => r,
        Err(_) => {
            return Ok(InspectRepoResponse {
                ok: true,
                is_git_repo: false,
                head_ref: String::new(),
                head_branch: String::new(),
                head_oid: String::new(),
                head_short_oid: String::new(),
                is_detached: false,
                is_unborn: false,
                is_bare: false,
                branches: Vec::new(),
                tags: Vec::new(),
                error_message: None,
            });
        }
    };

    let is_bare = repo.is_bare();
    let head = repo
        .head()
        .map_err(|e| format!("failed to read HEAD: {e}"))?;
    let is_detached = head.is_detached();
    let is_unborn = head.is_unborn();
    let referent = head.referent_name().map(|n| {
        (
            n.as_bstr().to_str_lossy().into_owned(),
            n.shorten().to_str_lossy().into_owned(),
        )
    });

    let head_ref = if is_detached {
        "HEAD".to_string()
    } else {
        referent
            .as_ref()
            .map(|(full, _)| full.clone())
            .unwrap_or_else(|| "HEAD".to_string())
    };
    let head_branch = if is_detached {
        String::new()
    } else {
        referent
            .as_ref()
            .map(|(_, short)| short.clone())
            .unwrap_or_default()
    };

    let head_oid = if is_unborn {
        String::new()
    } else {
        head.into_peeled_id()
            .map_err(|e| format!("failed to resolve HEAD commit: {e}"))?
            .to_string()
    };
    let head_short_oid = short_oid(&head_oid);

    let refs = repo
        .references()
        .map_err(|e| format!("failed to read references: {e}"))?;

    let mut branches = Vec::new();
    if let Ok(iter) = refs.local_branches() {
        for item in iter {
            let mut reference = match item {
                Ok(r) => r,
                Err(_) => continue,
            };
            let full_ref = reference.name().as_bstr().to_str_lossy().into_owned();
            let name = reference.name().shorten().to_str_lossy().into_owned();
            let oid = match reference.peel_to_commit() {
                Ok(commit) => commit.id().to_string(),
                Err(_) => continue,
            };
            let short = short_oid(&oid);
            let is_head = !is_detached && !is_unborn && full_ref == head_ref;
            branches.push(BranchInfo {
                name,
                full_ref,
                oid,
                short_oid: short,
                is_head,
            });
        }
    }
    branches.sort_by(|a, b| a.name.cmp(&b.name));

    let mut tags = Vec::new();
    if let Ok(iter) = refs.tags() {
        for item in iter {
            let mut reference = match item {
                Ok(r) => r,
                Err(_) => continue,
            };
            let full_ref = reference.name().as_bstr().to_str_lossy().into_owned();
            let name = reference.name().shorten().to_str_lossy().into_owned();
            let oid = match reference.peel_to_id() {
                Ok(id) => id.to_string(),
                Err(_) => continue,
            };
            let short = short_oid(&oid);
            tags.push(TagInfo {
                name,
                full_ref,
                oid,
                short_oid: short,
            });
        }
    }
    tags.sort_by(|a, b| a.name.cmp(&b.name));

    Ok(InspectRepoResponse {
        ok: true,
        is_git_repo: true,
        head_ref,
        head_branch,
        head_oid,
        head_short_oid,
        is_detached,
        is_unborn,
        is_bare,
        branches,
        tags,
        error_message: None,
    })
}

pub fn list_commits(
    root_path: &str,
    ref_or_oid: Option<&str>,
    rel_file_path: Option<&str>,
    skip: u32,
    limit: u32,
) -> Result<ListCommitsResponse, String> {
    let repo = open_repo(root_path)?;
    let normalized_filter = match rel_file_path.map(str::trim).filter(|s| !s.is_empty()) {
        Some(p) => Some(sanitize_rel_path(p)?),
        None => None,
    };

    let effective_limit = if limit == 0 {
        50usize
    } else {
        (limit as usize).clamp(1, 500)
    };
    let skip_count = skip as usize;

    let Some(start_oid) = resolve_commit_oid(&repo, ref_or_oid)? else {
        return Ok(ListCommitsResponse {
            ok: true,
            has_more: false,
            commits: Vec::new(),
            error_message: None,
        });
    };

    let walk = repo
        .rev_walk([start_oid])
        .sorting(gix::revision::walk::Sorting::ByCommitTime(Default::default()))
        .all()
        .map_err(|e| format!("failed to start revision walk: {e}"))?;

    let mut matched_seen = 0usize;
    let mut commits = Vec::with_capacity(effective_limit);
    let mut has_more = false;

    for info_res in walk {
        let info = info_res.map_err(|e| format!("revision walk error: {e}"))?;
        let commit = repo
            .find_commit(info.id)
            .map_err(|e| format!("failed to load commit {}: {e}", info.id))?;

        if let Some(ref rel_path) = normalized_filter {
            if !commit_touches_path(&repo, &commit, rel_path)? {
                continue;
            }
        }

        if matched_seen < skip_count {
            matched_seen += 1;
            continue;
        }

        if commits.len() < effective_limit {
            commits.push(commit_to_info(&commit)?);
        } else {
            has_more = true;
            break;
        }
    }

    Ok(ListCommitsResponse {
        ok: true,
        has_more,
        commits,
        error_message: None,
    })
}

fn tree_entry_sig(
    tree: &gix::Tree<'_>,
    rel_path: &Path,
) -> Result<Option<(EntryMode, gix::ObjectId)>, String> {
    let entry = tree
        .lookup_entry_by_path(rel_path)
        .map_err(|e| format!("failed to lookup path in tree: {e}"))?;
    Ok(entry.map(|e| (e.mode(), e.object_id())))
}

fn commit_touches_path(
    repo: &gix::Repository,
    commit: &gix::Commit<'_>,
    rel_path: &str,
) -> Result<bool, String> {
    let path = Path::new(rel_path);
    let tree = commit
        .tree()
        .map_err(|e| format!("failed to read commit tree: {e}"))?;
    let cur_sig = tree_entry_sig(&tree, path)?;

    let parent_ids: Vec<gix::ObjectId> = commit.parent_ids().map(|id| id.detach()).collect();
    if parent_ids.is_empty() {
        return Ok(cur_sig.is_some());
    }

    // Matches `git log -- <path>` (non-TREESAME against every parent).
    for pid in parent_ids {
        let p_commit = repo
            .find_commit(pid)
            .map_err(|e| format!("failed to read parent commit {pid}: {e}"))?;
        let p_tree = p_commit
            .tree()
            .map_err(|e| format!("failed to read parent tree: {e}"))?;
        let p_sig = tree_entry_sig(&p_tree, path)?;
        if p_sig == cur_sig {
            return Ok(false);
        }
    }
    Ok(true)
}

pub fn get_commit_detail(root_path: &str, commit_oid: &str) -> Result<CommitDetailResponse, String> {
    let repo = open_repo(root_path)?;
    let spec = commit_oid.trim();
    if spec.is_empty() {
        return Err("commit_oid must not be empty".to_string());
    }
    let Some(oid) = resolve_commit_oid(&repo, Some(spec))? else {
        return Err("commit_oid resolved to unborn HEAD".to_string());
    };
    let commit = repo
        .find_commit(oid)
        .map_err(|e| format!("failed to read commit {oid}: {e}"))?;
    let commit_info = commit_to_info(&commit)?;

    let new_tree = commit
        .tree()
        .map_err(|e| format!("failed to read commit tree: {e}"))?;
    let old_tree = match commit.parent_ids().next() {
        Some(pid) => repo
            .find_commit(pid)
            .map_err(|e| format!("failed to read parent commit: {e}"))?
            .tree()
            .map_err(|e| format!("failed to read parent tree: {e}"))?,
        None => repo.empty_tree(),
    };

    let (files, total_additions, total_deletions) =
        summarize_tree_diff(&repo, &old_tree, &new_tree)?;

    Ok(CommitDetailResponse {
        ok: true,
        commit: commit_info,
        files,
        total_additions,
        total_deletions,
        error_message: None,
    })
}

pub fn diff_commit_file(
    root_path: &str,
    commit_oid: &str,
    rel_path: &str,
    context_lines: u32,
) -> Result<DiffFileResponse, String> {
    let repo = open_repo(root_path)?;
    let spec = commit_oid.trim();
    if spec.is_empty() {
        return Err("commit_oid must not be empty".to_string());
    }
    let norm_path = sanitize_rel_path(rel_path)?;
    let Some(oid) = resolve_commit_oid(&repo, Some(spec))? else {
        return Err("commit_oid resolved to unborn HEAD".to_string());
    };
    let commit = repo
        .find_commit(oid)
        .map_err(|e| format!("failed to read commit {oid}: {e}"))?;

    let new_tree = commit
        .tree()
        .map_err(|e| format!("failed to read commit tree: {e}"))?;
    let old_tree = match commit.parent_ids().next() {
        Some(pid) => repo
            .find_commit(pid)
            .map_err(|e| format!("failed to read parent commit: {e}"))?
            .tree()
            .map_err(|e| format!("failed to read parent tree: {e}"))?,
        None => repo.empty_tree(),
    };

    diff_file_between_trees(&repo, &old_tree, &new_tree, &norm_path, context_lines)
}

pub fn diff_refs_summary(
    root_path: &str,
    base_ref: &str,
    target_ref: &str,
) -> Result<DiffRefsSummaryResponse, String> {
    let repo = open_repo(root_path)?;
    if base_ref.trim().is_empty() || target_ref.trim().is_empty() {
        return Err("base_ref_or_oid and target_ref_or_oid must not be empty".to_string());
    }
    let base_oid = resolve_commit_oid(&repo, Some(base_ref))?
        .ok_or_else(|| "base ref is unborn".to_string())?;
    let target_oid = resolve_commit_oid(&repo, Some(target_ref))?
        .ok_or_else(|| "target ref is unborn".to_string())?;

    let base_tree = repo
        .find_commit(base_oid)
        .map_err(|e| format!("failed to read base commit: {e}"))?
        .tree()
        .map_err(|e| format!("failed to read base tree: {e}"))?;
    let target_tree = repo
        .find_commit(target_oid)
        .map_err(|e| format!("failed to read target commit: {e}"))?
        .tree()
        .map_err(|e| format!("failed to read target tree: {e}"))?;

    let (files, total_additions, total_deletions) =
        summarize_tree_diff(&repo, &base_tree, &target_tree)?;

    Ok(DiffRefsSummaryResponse {
        ok: true,
        files,
        total_additions,
        total_deletions,
        error_message: None,
    })
}

pub fn diff_refs_file(
    root_path: &str,
    base_ref: &str,
    target_ref: &str,
    rel_path: &str,
    context_lines: u32,
) -> Result<DiffFileResponse, String> {
    let repo = open_repo(root_path)?;
    if base_ref.trim().is_empty() || target_ref.trim().is_empty() {
        return Err("base_ref_or_oid and target_ref_or_oid must not be empty".to_string());
    }
    let norm_path = sanitize_rel_path(rel_path)?;
    let base_oid = resolve_commit_oid(&repo, Some(base_ref))?
        .ok_or_else(|| "base ref is unborn".to_string())?;
    let target_oid = resolve_commit_oid(&repo, Some(target_ref))?
        .ok_or_else(|| "target ref is unborn".to_string())?;

    let base_tree = repo
        .find_commit(base_oid)
        .map_err(|e| format!("failed to read base commit: {e}"))?
        .tree()
        .map_err(|e| format!("failed to read base tree: {e}"))?;
    let target_tree = repo
        .find_commit(target_oid)
        .map_err(|e| format!("failed to read target commit: {e}"))?
        .tree()
        .map_err(|e| format!("failed to read target tree: {e}"))?;

    diff_file_between_trees(&repo, &base_tree, &target_tree, &norm_path, context_lines)
}

fn read_blob_bytes(repo: &gix::Repository, oid: gix::ObjectId) -> Result<Vec<u8>, String> {
    let obj = repo
        .find_object(oid)
        .map_err(|e| format!("failed to read object {oid}: {e}"))?;
    Ok(obj.data.clone())
}

fn summarize_tree_diff(
    repo: &gix::Repository,
    old_tree: &gix::Tree<'_>,
    new_tree: &gix::Tree<'_>,
) -> Result<(Vec<ChangedFileSummary>, u32, u32), String> {
    let changes = repo
        .diff_tree_to_tree(Some(old_tree), Some(new_tree), None)
        .map_err(|e| format!("failed to diff trees: {e}"))?;

    let mut files = Vec::new();
    let mut total_additions = 0u32;
    let mut total_deletions = 0u32;

    for change in changes {
        match change {
            ChangeDetached::Addition {
                location,
                entry_mode,
                id,
                ..
            } => {
                if !is_blob_like(entry_mode) {
                    continue;
                }
                let path = location.to_str_lossy().into_owned();
                let new_bytes = read_blob_bytes(repo, id)?;
                let stats = compute_diff_stats(&[], &new_bytes);
                total_additions = total_additions.saturating_add(stats.additions);
                files.push(ChangedFileSummary {
                    old_path: path.clone(),
                    path,
                    status: "A".to_string(),
                    additions: stats.additions,
                    deletions: 0,
                    is_binary: stats.is_binary,
                });
            }
            ChangeDetached::Deletion {
                location,
                entry_mode,
                id,
                ..
            } => {
                if !is_blob_like(entry_mode) {
                    continue;
                }
                let path = location.to_str_lossy().into_owned();
                let old_bytes = read_blob_bytes(repo, id)?;
                let stats = compute_diff_stats(&old_bytes, &[]);
                total_deletions = total_deletions.saturating_add(stats.deletions);
                files.push(ChangedFileSummary {
                    old_path: path.clone(),
                    path,
                    status: "D".to_string(),
                    additions: 0,
                    deletions: stats.deletions,
                    is_binary: stats.is_binary,
                });
            }
            ChangeDetached::Modification {
                location,
                previous_entry_mode,
                previous_id,
                entry_mode,
                id,
            } => {
                if !is_blob_like(entry_mode) && !is_blob_like(previous_entry_mode) {
                    continue;
                }
                let path = location.to_str_lossy().into_owned();
                let old_bytes = if is_blob_like(previous_entry_mode) {
                    read_blob_bytes(repo, previous_id)?
                } else {
                    Vec::new()
                };
                let new_bytes = if is_blob_like(entry_mode) {
                    read_blob_bytes(repo, id)?
                } else {
                    Vec::new()
                };
                let stats = compute_diff_stats(&old_bytes, &new_bytes);
                total_additions = total_additions.saturating_add(stats.additions);
                total_deletions = total_deletions.saturating_add(stats.deletions);
                let is_type_change = (previous_entry_mode.kind() == EntryKind::Link)
                    != (entry_mode.kind() == EntryKind::Link);
                files.push(ChangedFileSummary {
                    old_path: path.clone(),
                    path,
                    status: if is_type_change { "T" } else { "M" }.to_string(),
                    additions: stats.additions,
                    deletions: stats.deletions,
                    is_binary: stats.is_binary,
                });
            }
            ChangeDetached::Rewrite {
                source_location,
                source_entry_mode,
                source_id,
                location,
                entry_mode,
                id,
                copy,
                ..
            } => {
                if !is_blob_like(entry_mode) {
                    continue;
                }
                let path = location.to_str_lossy().into_owned();
                let old_path = source_location.to_str_lossy().into_owned();
                let old_bytes = if is_blob_like(source_entry_mode) {
                    read_blob_bytes(repo, source_id)?
                } else {
                    Vec::new()
                };
                let new_bytes = read_blob_bytes(repo, id)?;
                let stats = compute_diff_stats(&old_bytes, &new_bytes);
                total_additions = total_additions.saturating_add(stats.additions);
                total_deletions = total_deletions.saturating_add(stats.deletions);
                files.push(ChangedFileSummary {
                    path,
                    old_path,
                    status: if copy { "A" } else { "R" }.to_string(),
                    additions: stats.additions,
                    deletions: stats.deletions,
                    is_binary: stats.is_binary,
                });
            }
        }
    }

    files.sort_by(|a, b| a.path.cmp(&b.path));
    Ok((files, total_additions, total_deletions))
}

fn diff_file_between_trees(
    repo: &gix::Repository,
    old_tree: &gix::Tree<'_>,
    new_tree: &gix::Tree<'_>,
    norm_path: &str,
    context_lines: u32,
) -> Result<DiffFileResponse, String> {
    let changes = repo
        .diff_tree_to_tree(Some(old_tree), Some(new_tree), None)
        .map_err(|e| format!("failed to diff trees: {e}"))?;

    // Prefer exact match on new/current location, falling back to source_location (e.g. deleted/renamed).
    let mut matched: Option<ChangeDetached> = None;
    for change in changes {
        let loc = match &change {
            ChangeDetached::Addition { location, .. }
            | ChangeDetached::Deletion { location, .. }
            | ChangeDetached::Modification { location, .. }
            | ChangeDetached::Rewrite { location, .. } => location.to_str_lossy(),
        };
        if loc == norm_path {
            matched = Some(change);
            break;
        }
        if let ChangeDetached::Rewrite {
            source_location, ..
        } = &change
        {
            if source_location.to_str_lossy() == norm_path && matched.is_none() {
                matched = Some(change);
            }
        }
    }

    let Some(change) = matched else {
        // Check if file exists unchanged in both trees.
        if let Some(entry) = new_tree
            .lookup_entry_by_path(Path::new(norm_path))
            .map_err(|e| format!("failed to lookup path: {e}"))?
        {
            let oid_str = entry.object_id().to_string();
            let data = read_blob_bytes(repo, entry.object_id())?;
            return Ok(DiffFileResponse {
                ok: true,
                path: norm_path.to_string(),
                old_path: norm_path.to_string(),
                status: "M".to_string(),
                old_oid: oid_str.clone(),
                new_oid: oid_str,
                is_binary: is_binary_bytes(&data),
                truncated: false,
                additions: 0,
                deletions: 0,
                hunks: Vec::new(),
                error_message: None,
            });
        }
        return Err(format!(
            "path '{norm_path}' was not modified or found in diff"
        ));
    };

    let (path, old_path, status, old_oid, new_oid, old_bytes, new_bytes) = match change {
        ChangeDetached::Addition {
            location,
            entry_mode,
            id,
            ..
        } => {
            if !is_blob_like(entry_mode) {
                return Err(format!("'{norm_path}' is not a file blob"));
            }
            let p = location.to_str_lossy().into_owned();
            let new_b = read_blob_bytes(repo, id)?;
            (
                p.clone(),
                p,
                "A".to_string(),
                String::new(),
                id.to_string(),
                Vec::new(),
                new_b,
            )
        }
        ChangeDetached::Deletion {
            location,
            entry_mode,
            id,
            ..
        } => {
            if !is_blob_like(entry_mode) {
                return Err(format!("'{norm_path}' is not a file blob"));
            }
            let p = location.to_str_lossy().into_owned();
            let old_b = read_blob_bytes(repo, id)?;
            (
                p.clone(),
                p,
                "D".to_string(),
                id.to_string(),
                String::new(),
                old_b,
                Vec::new(),
            )
        }
        ChangeDetached::Modification {
            location,
            previous_entry_mode,
            previous_id,
            entry_mode,
            id,
        } => {
            let p = location.to_str_lossy().into_owned();
            let old_b = if is_blob_like(previous_entry_mode) {
                read_blob_bytes(repo, previous_id)?
            } else {
                Vec::new()
            };
            let new_b = if is_blob_like(entry_mode) {
                read_blob_bytes(repo, id)?
            } else {
                Vec::new()
            };
            let is_type_change = (previous_entry_mode.kind() == EntryKind::Link)
                != (entry_mode.kind() == EntryKind::Link);
            (
                p.clone(),
                p,
                if is_type_change { "T" } else { "M" }.to_string(),
                previous_id.to_string(),
                id.to_string(),
                old_b,
                new_b,
            )
        }
        ChangeDetached::Rewrite {
            source_location,
            source_entry_mode,
            source_id,
            location,
            entry_mode,
            id,
            copy,
            ..
        } => {
            if !is_blob_like(entry_mode) {
                return Err(format!("'{norm_path}' is not a file blob"));
            }
            let p = location.to_str_lossy().into_owned();
            let old_p = source_location.to_str_lossy().into_owned();
            let old_b = if is_blob_like(source_entry_mode) {
                read_blob_bytes(repo, source_id)?
            } else {
                Vec::new()
            };
            let new_b = read_blob_bytes(repo, id)?;
            (
                p,
                old_p,
                if copy { "A" } else { "R" }.to_string(),
                source_id.to_string(),
                id.to_string(),
                old_b,
                new_b,
            )
        }
    };

    let diff = compute_unified_diff(&old_bytes, &new_bytes, context_lines);
    Ok(DiffFileResponse {
        ok: true,
        path,
        old_path,
        status,
        old_oid,
        new_oid,
        is_binary: diff.is_binary,
        truncated: diff.truncated,
        additions: diff.additions,
        deletions: diff.deletions,
        hunks: diff.hunks,
        error_message: None,
    })
}

pub fn read_blob_at_commit(
    root_path: &str,
    commit_oid: &str,
    rel_path: &str,
    max_bytes: u64,
) -> Result<ReadBlobResponse, String> {
    let repo = open_repo(root_path)?;
    let spec = commit_oid.trim();
    if spec.is_empty() {
        return Err("commit_oid must not be empty".to_string());
    }
    let norm_path = sanitize_rel_path(rel_path)?;
    let effective_max = if max_bytes == 0 {
        DEFAULT_MAX_BLOB_BYTES
    } else {
        max_bytes
    };

    let Some(oid) = resolve_commit_oid(&repo, Some(spec))? else {
        return Err("commit_oid resolved to unborn HEAD".to_string());
    };
    let commit = repo
        .find_commit(oid)
        .map_err(|e| format!("failed to read commit {oid}: {e}"))?;
    let tree = commit
        .tree()
        .map_err(|e| format!("failed to read commit tree: {e}"))?;

    let entry = tree
        .lookup_entry_by_path(Path::new(&norm_path))
        .map_err(|e| format!("failed to lookup '{norm_path}': {e}"))?;

    let Some(entry) = entry else {
        return Ok(ReadBlobResponse {
            ok: true,
            exists: false,
            is_binary: false,
            oversize: false,
            size_bytes: 0,
            oid: String::new(),
            content_utf8: String::new(),
            error_message: None,
        });
    };

    if entry.mode().is_tree() {
        return Err(format!("'{norm_path}' is a directory, not a file"));
    }

    let blob_oid = entry.object_id();
    let obj = repo
        .find_object(blob_oid)
        .map_err(|e| format!("failed to read blob {blob_oid}: {e}"))?;
    let size_bytes = obj.data.len() as u64;

    if size_bytes > effective_max {
        return Ok(ReadBlobResponse {
            ok: true,
            exists: true,
            is_binary: false,
            oversize: true,
            size_bytes,
            oid: blob_oid.to_string(),
            content_utf8: String::new(),
            error_message: None,
        });
    }

    if is_binary_bytes(&obj.data) {
        return Ok(ReadBlobResponse {
            ok: true,
            exists: true,
            is_binary: true,
            oversize: false,
            size_bytes,
            oid: blob_oid.to_string(),
            content_utf8: String::new(),
            error_message: None,
        });
    }

    let content_utf8 = String::from_utf8_lossy(&obj.data).into_owned();
    Ok(ReadBlobResponse {
        ok: true,
        exists: true,
        is_binary: false,
        oversize: false,
        size_bytes,
        oid: blob_oid.to_string(),
        content_utf8,
        error_message: None,
    })
}
