use std::collections::HashMap;
use std::path::Path;

use gix::bstr::ByteSlice;

use crate::diff::{count_lines, is_binary_bytes};
use crate::repo::{is_blob_like, open_repo, resolve_commit_oid, sanitize_rel_path, short_oid};
use crate::types::{BlameFileResponse, BlameRangeItem};

struct CachedCommitMeta {
    oid: String,
    short_oid: String,
    author_name: String,
    author_email: String,
    author_time_sec: i64,
    summary: String,
}

/// Computes line-level blame hunks for `rel_path` at `rev_or_null` (NULL/empty => HEAD).
pub fn blame_file(
    root_path: &str,
    rev_or_null: Option<&str>,
    rel_path: &str,
    max_commits: u32,
) -> Result<BlameFileResponse, String> {
    let repo = open_repo(root_path)?;
    let norm_path = sanitize_rel_path(rel_path)?;

    let Some(rev_oid) = resolve_commit_oid(&repo, rev_or_null)? else {
        return Err("cannot blame file in an unborn repository".to_string());
    };
    let rev_commit = repo
        .find_commit(rev_oid)
        .map_err(|e| format!("failed to read revision commit {rev_oid}: {e}"))?;
    let tree = rev_commit
        .tree()
        .map_err(|e| format!("failed to read revision tree: {e}"))?;

    let entry = tree
        .lookup_entry_by_path(Path::new(&norm_path))
        .map_err(|e| format!("failed to lookup '{norm_path}': {e}"))?
        .ok_or_else(|| format!("'{norm_path}' does not exist at revision {rev_oid}"))?;

    if !is_blob_like(entry.mode()) {
        return Err(format!("'{norm_path}' is not a blameable file blob"));
    }

    let blob = repo
        .find_object(entry.object_id())
        .map_err(|e| format!("failed to read blob for '{norm_path}': {e}"))?;
    if is_binary_bytes(&blob.data) {
        return Err(format!("'{norm_path}' is a binary file"));
    }
    let total_lines = count_lines(&blob.data);

    // Optional commit-depth cutoff to bound huge histories on mobile.
    let effective_max_commits = if max_commits == 0 {
        2000usize
    } else {
        max_commits as usize
    };
    let cutoff_time = compute_depth_cutoff_time(&repo, rev_oid, effective_max_commits)?;

    let mut opts = gix::repository::blame_file::Options::default();
    opts.since = cutoff_time;

    let outcome = repo
        .blame_file(norm_path.as_bytes().as_bstr(), rev_oid, opts)
        .map_err(|e| format!("failed to blame '{norm_path}': {e}"))?;

    let mut meta_cache: HashMap<gix::ObjectId, CachedCommitMeta> = HashMap::new();
    let mut ranges = Vec::with_capacity(outcome.entries.len());

    for entry in outcome.entries {
        let start_line = entry.range_in_blamed_file.start.saturating_add(1);
        let line_count = entry
            .range_in_blamed_file
            .end
            .saturating_sub(entry.range_in_blamed_file.start);
        if line_count == 0 {
            continue;
        }
        let orig_start_line = entry.range_in_source_file.start.saturating_add(1);

        let meta = match meta_cache.get(&entry.commit_id) {
            Some(cached) => cached,
            None => {
                let loaded = load_commit_meta(&repo, entry.commit_id);
                meta_cache.entry(entry.commit_id).or_insert(loaded)
            }
        };

        ranges.push(BlameRangeItem {
            start_line,
            line_count,
            orig_start_line,
            oid: meta.oid.clone(),
            short_oid: meta.short_oid.clone(),
            author_name: meta.author_name.clone(),
            author_email: meta.author_email.clone(),
            author_time_sec: meta.author_time_sec,
            summary: meta.summary.clone(),
        });
    }

    Ok(BlameFileResponse {
        ok: true,
        path: norm_path,
        rev_oid: rev_oid.to_string(),
        total_lines,
        ranges,
        error_message: None,
    })
}

fn compute_depth_cutoff_time(
    repo: &gix::Repository,
    rev_oid: gix::ObjectId,
    max_commits: usize,
) -> Result<Option<gix::date::Time>, String> {
    let walk = repo
        .rev_walk([rev_oid])
        .sorting(gix::revision::walk::Sorting::ByCommitTime(Default::default()))
        .all()
        .map_err(|e| format!("failed to scan history depth: {e}"))?;

    let mut count = 0usize;
    let mut last_commit_id: Option<gix::ObjectId> = None;
    for item in walk {
        let info = item.map_err(|e| format!("history depth scan error: {e}"))?;
        count += 1;
        last_commit_id = Some(info.id);
        if count > max_commits {
            if let Some(cid) = last_commit_id {
                if let Ok(commit) = repo.find_commit(cid) {
                    if let Ok(time) = commit.time() {
                        return Ok(Some(time));
                    }
                }
            }
            return Ok(None);
        }
    }
    Ok(None)
}

fn load_commit_meta(repo: &gix::Repository, commit_id: gix::ObjectId) -> CachedCommitMeta {
    if commit_id.is_null() {
        let oid = commit_id.to_string();
        return CachedCommitMeta {
            short_oid: short_oid(&oid),
            oid,
            author_name: "Boundary".to_string(),
            author_email: String::new(),
            author_time_sec: 0,
            summary: String::new(),
        };
    }

    match repo.find_commit(commit_id) {
        Ok(commit) => {
            let oid = commit.id().to_string();
            let short = short_oid(&oid);
            let (author_name, author_email, author_time_sec) = match commit.author() {
                Ok(a) => (
                    a.name.to_str_lossy().into_owned(),
                    a.email.to_str_lossy().into_owned(),
                    a.time().map(|t| t.seconds).unwrap_or(0),
                ),
                Err(_) => (String::new(), String::new(), 0),
            };
            let raw_msg = commit.message_raw_sloppy().to_str_lossy();
            let summary = raw_msg
                .trim_end_matches(&['\r', '\n'][..])
                .lines()
                .next()
                .unwrap_or("")
                .to_string();

            CachedCommitMeta {
                oid,
                short_oid: short,
                author_name,
                author_email,
                author_time_sec,
                summary,
            }
        }
        Err(_) => {
            let oid = commit_id.to_string();
            CachedCommitMeta {
                short_oid: short_oid(&oid),
                oid,
                author_name: "Unknown".to_string(),
                author_email: String::new(),
                author_time_sec: 0,
                summary: String::new(),
            }
        }
    }
}
