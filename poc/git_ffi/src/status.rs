use std::collections::BTreeMap;
use std::fs;
use std::path::Path;

use gix::bstr::{BString, ByteSlice};
use gix::status::index_worktree::Item as WorktreeItem;
use gix::status::plumbing::index_as_worktree::{Change as WorktreeChange, EntryStatus};

use crate::diff::{compute_unified_diff, extract_gutter_markers, is_binary_bytes};
use crate::repo::{is_blob_like, open_repo, resolve_commit_oid, sanitize_rel_path};
use crate::types::{
    DiffWorkingFileResponse, WorkingTreeEntry, WorkingTreeStatusResponse,
};

#[derive(Default)]
struct StatusAccumulator {
    staged_status: Option<&'static str>,
    unstaged_status: Option<&'static str>,
    staged: bool,
    unstaged: bool,
}

/// Performs a strictly read-only working-tree vs index vs HEAD status scan.
pub fn working_tree_status(
    root_path: &str,
    max_entries: u32,
) -> Result<WorkingTreeStatusResponse, String> {
    let repo = open_repo(root_path)?;
    if repo.is_bare() || repo.workdir().is_none() {
        return Err("repository is bare and has no working tree".to_string());
    }

    let effective_max = if max_entries == 0 {
        2000usize
    } else {
        (max_entries as usize).clamp(1, 10_000)
    };

    let head_oid = resolve_commit_oid(&repo, None)?
        .map(|id| id.to_string())
        .unwrap_or_default();

    let platform = repo
        .status(gix::progress::Discard)
        .map_err(|e| format!("failed to initialize status scan: {e}"))?;
    let iter = platform
        .into_iter(Vec::<BString>::new())
        .map_err(|e| format!("failed to iterate status entries: {e}"))?;

    let mut map: BTreeMap<String, StatusAccumulator> = BTreeMap::new();

    for item_res in iter {
        let item = item_res.map_err(|e| format!("status scan item error: {e}"))?;
        match item {
            gix::status::Item::TreeIndex(change) => match change {
                gix::diff::index::Change::Addition { location, .. } => {
                    let path = location.to_str_lossy().into_owned();
                    let acc = map.entry(path).or_default();
                    acc.staged = true;
                    acc.staged_status = Some("A");
                }
                gix::diff::index::Change::Deletion { location, .. } => {
                    let path = location.to_str_lossy().into_owned();
                    let acc = map.entry(path).or_default();
                    acc.staged = true;
                    acc.staged_status = Some("D");
                }
                gix::diff::index::Change::Modification { location, .. } => {
                    let path = location.to_str_lossy().into_owned();
                    let acc = map.entry(path).or_default();
                    acc.staged = true;
                    acc.staged_status = Some("M");
                }
                gix::diff::index::Change::Rewrite { location, .. } => {
                    let path = location.to_str_lossy().into_owned();
                    let acc = map.entry(path).or_default();
                    acc.staged = true;
                    acc.staged_status = Some("R");
                }
            },
            gix::status::Item::IndexWorktree(wt_item) => {
                let path = wt_item.rela_path().to_str_lossy().into_owned();
                match wt_item {
                    WorktreeItem::Modification { status, .. } => {
                        let code = match status {
                            EntryStatus::Change(WorktreeChange::Removed) => Some("D"),
                            EntryStatus::Change(_) => Some("M"),
                            EntryStatus::Conflict { .. } => Some("M"),
                            EntryStatus::IntentToAdd => Some("A"),
                            EntryStatus::NeedsUpdate { .. } => None,
                        };
                        if let Some(st) = code {
                            let acc = map.entry(path).or_default();
                            acc.unstaged = true;
                            acc.unstaged_status = Some(st);
                        }
                    }
                    WorktreeItem::DirectoryContents { entry, .. } => {
                        if matches!(entry.status, gix::dir::entry::Status::Untracked) {
                            let acc = map.entry(path).or_default();
                            acc.unstaged = true;
                            acc.unstaged_status = Some("U");
                        }
                    }
                    WorktreeItem::Rewrite { .. } => {
                        let acc = map.entry(path).or_default();
                        acc.unstaged = true;
                        acc.unstaged_status = Some("R");
                    }
                }
            }
        }
    }

    let truncated = map.len() > effective_max;
    let entries = map
        .into_iter()
        .take(effective_max)
        .map(|(path, acc)| {
            let status = acc
                .unstaged_status
                .or(acc.staged_status)
                .unwrap_or("M")
                .to_string();
            WorkingTreeEntry {
                path,
                status,
                staged: acc.staged,
                unstaged: acc.unstaged,
            }
        })
        .collect();

    Ok(WorkingTreeStatusResponse {
        ok: true,
        head_oid,
        truncated,
        entries,
        error_message: None,
    })
}

/// Diffs a single working-tree file against HEAD (or empty for untracked/staged-new files).
pub fn diff_working_file(
    root_path: &str,
    rel_path: &str,
    context_lines: u32,
) -> Result<DiffWorkingFileResponse, String> {
    let repo = open_repo(root_path)?;
    let workdir = repo
        .workdir()
        .ok_or_else(|| "repository is bare and has no working tree".to_string())?;
    let norm_path = sanitize_rel_path(rel_path)?;

    // Read HEAD blob bytes (if HEAD exists and file is present in HEAD).
    let head_bytes: Option<Vec<u8>> = match resolve_commit_oid(&repo, None)? {
        Some(head_oid) => {
            let commit = repo
                .find_commit(head_oid)
                .map_err(|e| format!("failed to read HEAD commit: {e}"))?;
            let tree = commit
                .tree()
                .map_err(|e| format!("failed to read HEAD tree: {e}"))?;
            match tree
                .lookup_entry_by_path(Path::new(&norm_path))
                .map_err(|e| format!("failed to lookup '{norm_path}' in HEAD: {e}"))?
            {
                Some(entry) if is_blob_like(entry.mode()) => {
                    let obj = repo
                        .find_object(entry.object_id())
                        .map_err(|e| format!("failed to read HEAD blob: {e}"))?;
                    Some(obj.data.clone())
                }
                Some(_) => {
                    return Err(format!("'{norm_path}' in HEAD is not a file blob"));
                }
                None => None,
            }
        }
        None => None,
    };

    // Read working-tree bytes directly without touching git index.
    let fs_path = workdir.join(&norm_path);
    let wt_bytes: Option<Vec<u8>> = match fs::symlink_metadata(&fs_path) {
        Ok(meta) => {
            if meta.is_dir() {
                return Err(format!("'{norm_path}' is a directory in the working tree"));
            }
            if meta.file_type().is_symlink() {
                let target = fs::read_link(&fs_path)
                    .map_err(|e| format!("failed to read symlink '{norm_path}': {e}"))?;
                Some(target.to_string_lossy().as_bytes().to_vec())
            } else {
                let data = fs::read(&fs_path)
                    .map_err(|e| format!("failed to read working file '{norm_path}': {e}"))?;
                Some(data)
            }
        }
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => None,
        Err(e) => {
            return Err(format!("failed to stat working file '{norm_path}': {e}"));
        }
    };

    let (status, old_slice, new_slice): (&str, Vec<u8>, Vec<u8>) = match (head_bytes, wt_bytes) {
        (None, None) => {
            return Err(format!(
                "'{norm_path}' does not exist in HEAD or working tree"
            ));
        }
        (None, Some(wt)) => {
            let in_index = repo
                .index_or_empty()
                .map(|idx| idx.entry_by_path(norm_path.as_bytes().as_bstr()).is_some())
                .unwrap_or(false);
            let st = if in_index { "A" } else { "U" };
            (st, Vec::new(), wt)
        }
        (Some(head), None) => ("D", head, Vec::new()),
        (Some(head), Some(wt)) => {
            if head == wt {
                let is_bin = is_binary_bytes(&wt);
                return Ok(DiffWorkingFileResponse {
                    ok: true,
                    path: norm_path,
                    status: " ".to_string(),
                    is_binary: is_bin,
                    additions: 0,
                    deletions: 0,
                    gutter_markers: Vec::new(),
                    hunks: Vec::new(),
                    error_message: None,
                });
            }
            ("M", head, wt)
        }
    };

    let diff = compute_unified_diff(&old_slice, &new_slice, context_lines);
    let gutter_markers = if diff.is_binary {
        Vec::new()
    } else {
        extract_gutter_markers(&diff.hunks)
    };

    Ok(DiffWorkingFileResponse {
        ok: true,
        path: norm_path,
        status: status.to_string(),
        is_binary: diff.is_binary,
        additions: diff.additions,
        deletions: diff.deletions,
        gutter_markers,
        hunks: diff.hunks,
        error_message: None,
    })
}
