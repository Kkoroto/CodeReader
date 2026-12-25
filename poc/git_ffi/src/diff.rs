use crate::types::{DiffHunk, DiffLine, GutterMarker, InlineSpan};

/// Number of leading bytes inspected for NUL (`\0`) during binary detection.
const BINARY_PROBE_BYTES: usize = 8192;

/// Hard memory/latency guard for mobile diff computation.
const MAX_DIFF_BYTES: usize = 2 * 1024 * 1024;
const MAX_DIFF_LINES: usize = 20_000;
/// Maximum Myers edit distance before falling back to a bounded block replacement.
const MAX_MYERS_EDIT_DISTANCE: usize = 4096;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum EditOp {
    Equal,
    Delete,
    Insert,
}

#[derive(Debug, Clone)]
struct RawDiffLine {
    op: EditOp,
    old_line: u32,
    new_line: u32,
    text: String,
}

/// Result of computing a unified diff between two blobs.
pub struct ComputedDiff {
    pub is_binary: bool,
    pub truncated: bool,
    pub additions: u32,
    pub deletions: u32,
    pub hunks: Vec<DiffHunk>,
}

/// Result of computing only additions, deletions, and binary status.
pub struct DiffStats {
    pub additions: u32,
    pub deletions: u32,
    pub is_binary: bool,
}

/// Returns `true` if the first 8192 bytes contain a NUL byte.
pub fn is_binary_bytes(data: &[u8]) -> bool {
    let probe_len = data.len().min(BINARY_PROBE_BYTES);
    data[..probe_len].contains(&0u8)
}

/// Normalizes context lines per header contract: default 3 when 0 or > 20.
pub fn normalize_context_lines(context_lines: u32) -> usize {
    if context_lines == 0 || context_lines > 20 {
        3
    } else {
        context_lines as usize
    }
}

/// Counts lines in UTF-8/text bytes matching standard Git line splitting.
pub fn count_lines(data: &[u8]) -> u32 {
    split_lines(data).len() as u32
}

/// Splits `data` into lines without trailing CR/LF, matching Git's line semantics.
fn split_lines(data: &[u8]) -> Vec<String> {
    if data.is_empty() {
        return Vec::new();
    }
    let mut lines: Vec<String> = data
        .split(|&b| b == b'\n')
        .map(|raw| {
            let trimmed = raw.strip_suffix(b"\r").unwrap_or(raw);
            String::from_utf8_lossy(trimmed).into_owned()
        })
        .collect();
    if data.ends_with(b"\n") {
        lines.pop();
    }
    lines
}

/// Computes only additions/deletions/binary status for summary views.
pub fn compute_diff_stats(old_bytes: &[u8], new_bytes: &[u8]) -> DiffStats {
    if is_binary_bytes(old_bytes) || is_binary_bytes(new_bytes) {
        return DiffStats {
            additions: 0,
            deletions: 0,
            is_binary: true,
        };
    }
    if old_bytes == new_bytes {
        return DiffStats {
            additions: 0,
            deletions: 0,
            is_binary: false,
        };
    }

    let diff = compute_unified_diff(old_bytes, new_bytes, 3);
    DiffStats {
        additions: diff.additions,
        deletions: diff.deletions,
        is_binary: false,
    }
}

/// Computes a bounded pure-Rust Myers unified diff with inline word/char spans.
pub fn compute_unified_diff(old_bytes: &[u8], new_bytes: &[u8], context_lines: u32) -> ComputedDiff {
    if is_binary_bytes(old_bytes) || is_binary_bytes(new_bytes) {
        return ComputedDiff {
            is_binary: true,
            truncated: false,
            additions: 0,
            deletions: 0,
            hunks: Vec::new(),
        };
    }

    if old_bytes == new_bytes {
        return ComputedDiff {
            is_binary: false,
            truncated: false,
            additions: 0,
            deletions: 0,
            hunks: Vec::new(),
        };
    }

    let mut truncated = old_bytes.len() > MAX_DIFF_BYTES || new_bytes.len() > MAX_DIFF_BYTES;
    let old_slice = if old_bytes.len() > MAX_DIFF_BYTES {
        &old_bytes[..MAX_DIFF_BYTES]
    } else {
        old_bytes
    };
    let new_slice = if new_bytes.len() > MAX_DIFF_BYTES {
        &new_bytes[..MAX_DIFF_BYTES]
    } else {
        new_bytes
    };

    let mut old_lines = split_lines(old_slice);
    let mut new_lines = split_lines(new_slice);

    if old_lines.len() > MAX_DIFF_LINES {
        old_lines.truncate(MAX_DIFF_LINES);
        truncated = true;
    }
    if new_lines.len() > MAX_DIFF_LINES {
        new_lines.truncate(MAX_DIFF_LINES);
        truncated = true;
    }

    // Trim shared prefix and suffix before running Myers diff.
    let mut prefix = 0usize;
    let min_len = old_lines.len().min(new_lines.len());
    while prefix < min_len && old_lines[prefix] == new_lines[prefix] {
        prefix += 1;
    }

    let mut suffix = 0usize;
    while suffix < (old_lines.len() - prefix).min(new_lines.len() - prefix)
        && old_lines[old_lines.len() - 1 - suffix] == new_lines[new_lines.len() - 1 - suffix]
    {
        suffix += 1;
    }

    let old_mid = &old_lines[prefix..old_lines.len() - suffix];
    let new_mid = &new_lines[prefix..new_lines.len() - suffix];

    let (mid_ops, myers_truncated) = myers_diff(old_mid, new_mid);
    if myers_truncated {
        truncated = true;
    }

    let mut raw_lines = Vec::with_capacity(old_lines.len() + mid_ops.len());
    let mut old_idx = 0usize;
    let mut new_idx = 0usize;

    for _ in 0..prefix {
        old_idx += 1;
        new_idx += 1;
        raw_lines.push(RawDiffLine {
            op: EditOp::Equal,
            old_line: old_idx as u32,
            new_line: new_idx as u32,
            text: old_lines[old_idx - 1].clone(),
        });
    }

    let mut additions: u32 = 0;
    let mut deletions: u32 = 0;
    for op in mid_ops {
        match op {
            EditOp::Equal => {
                old_idx += 1;
                new_idx += 1;
                raw_lines.push(RawDiffLine {
                    op: EditOp::Equal,
                    old_line: old_idx as u32,
                    new_line: new_idx as u32,
                    text: old_lines[old_idx - 1].clone(),
                });
            }
            EditOp::Delete => {
                old_idx += 1;
                deletions = deletions.saturating_add(1);
                raw_lines.push(RawDiffLine {
                    op: EditOp::Delete,
                    old_line: old_idx as u32,
                    new_line: 0,
                    text: old_lines[old_idx - 1].clone(),
                });
            }
            EditOp::Insert => {
                new_idx += 1;
                additions = additions.saturating_add(1);
                raw_lines.push(RawDiffLine {
                    op: EditOp::Insert,
                    old_line: 0,
                    new_line: new_idx as u32,
                    text: new_lines[new_idx - 1].clone(),
                });
            }
        }
    }

    for _ in 0..suffix {
        old_idx += 1;
        new_idx += 1;
        raw_lines.push(RawDiffLine {
            op: EditOp::Equal,
            old_line: old_idx as u32,
            new_line: new_idx as u32,
            text: old_lines[old_idx - 1].clone(),
        });
    }

    let ctx = normalize_context_lines(context_lines);
    let hunks = build_hunks(&raw_lines, ctx);

    ComputedDiff {
        is_binary: false,
        truncated,
        additions,
        deletions,
        hunks,
    }
}

/// Computes gutter markers (`ADD`, `MOD`, `DEL`) from unified diff hunks.
pub fn extract_gutter_markers(hunks: &[DiffHunk]) -> Vec<GutterMarker> {
    let mut markers = Vec::new();
    for hunk in hunks {
        let lines = &hunk.lines;
        let mut i = 0usize;
        let mut last_new_line = hunk.new_start.saturating_sub(1);

        while i < lines.len() {
            if lines[i].kind == " " {
                last_new_line = lines[i].new_line;
                i += 1;
                continue;
            }

            let mut del_count = 0usize;
            let mut add_start: Option<u32> = None;
            let mut add_end: u32 = 0;

            while i < lines.len() && lines[i].kind != " " {
                if lines[i].kind == "-" {
                    del_count += 1;
                } else if lines[i].kind == "+" {
                    if add_start.is_none() {
                        add_start = Some(lines[i].new_line);
                    }
                    add_end = lines[i].new_line;
                    last_new_line = lines[i].new_line;
                }
                i += 1;
            }

            match (del_count > 0, add_start) {
                (true, Some(start)) => markers.push(GutterMarker {
                    kind: "MOD".to_string(),
                    start_line: start,
                    end_line: add_end,
                }),
                (false, Some(start)) => markers.push(GutterMarker {
                    kind: "ADD".to_string(),
                    start_line: start,
                    end_line: add_end,
                }),
                (true, None) => {
                    let anchor = last_new_line.max(1);
                    markers.push(GutterMarker {
                        kind: "DEL".to_string(),
                        start_line: anchor,
                        end_line: anchor,
                    });
                }
                (false, None) => {}
            }
        }
    }
    markers
}

/// Myers O(ND) edit script with an explicit edit-distance cap.
fn myers_diff(old: &[String], new: &[String]) -> (Vec<EditOp>, bool) {
    let n = old.len();
    let m = new.len();

    if n == 0 && m == 0 {
        return (Vec::new(), false);
    }
    if n == 0 {
        return (vec![EditOp::Insert; m], false);
    }
    if m == 0 {
        return (vec![EditOp::Delete; n], false);
    }

    let max_d = (n + m).min(MAX_MYERS_EDIT_DISTANCE);
    let offset = max_d as isize;
    let width = 2 * max_d + 1;
    let mut v = vec![0isize; width];
    let mut trace: Vec<Vec<isize>> = Vec::new();

    for d in 0..=max_d {
        trace.push(v.clone());
        let d_i = d as isize;
        let mut k = -d_i;
        while k <= d_i {
            let idx = (k + offset) as usize;
            let mut x = if k == -d_i || (k != d_i && v[idx - 1] < v[idx + 1]) {
                v[idx + 1]
            } else {
                v[idx - 1] + 1
            };
            let mut y = x - k;

            while (x as usize) < n && (y as usize) < m && old[x as usize] == new[y as usize] {
                x += 1;
                y += 1;
            }
            v[idx] = x;

            if (x as usize) >= n && (y as usize) >= m {
                return (backtrack_myers(&trace, offset, n, m), false);
            }
            k += 2;
        }
    }

    // Fallback when edit distance exceeds MAX_MYERS_EDIT_DISTANCE: emit block replace.
    let mut ops = Vec::with_capacity(n + m);
    ops.resize(n, EditOp::Delete);
    ops.resize(n + m, EditOp::Insert);
    (ops, true)
}

fn backtrack_myers(trace: &[Vec<isize>], offset: isize, n: usize, m: usize) -> Vec<EditOp> {
    let mut ops = Vec::new();
    let mut x = n as isize;
    let mut y = m as isize;

    for (d, v) in trace.iter().enumerate().rev() {
        let d_i = d as isize;
        let k = x - y;
        let idx = (k + offset) as usize;

        let prev_k = if k == -d_i || (k != d_i && v[idx - 1] < v[idx + 1]) {
            k + 1
        } else {
            k - 1
        };
        let prev_x = v[(prev_k + offset) as usize];
        let prev_y = prev_x - prev_k;

        while x > prev_x && y > prev_y {
            ops.push(EditOp::Equal);
            x -= 1;
            y -= 1;
        }

        if d > 0 {
            if x == prev_x {
                ops.push(EditOp::Insert);
            } else {
                ops.push(EditOp::Delete);
            }
            x = prev_x;
            y = prev_y;
        }
    }

    ops.reverse();
    ops
}

fn build_hunks(raw_lines: &[RawDiffLine], context: usize) -> Vec<DiffHunk> {
    let change_indices: Vec<usize> = raw_lines
        .iter()
        .enumerate()
        .filter_map(|(idx, l)| (l.op != EditOp::Equal).then_some(idx))
        .collect();

    if change_indices.is_empty() {
        return Vec::new();
    }

    let mut groups: Vec<(usize, usize)> = Vec::new();
    let mut cur_start = change_indices[0].saturating_sub(context);
    let mut cur_end = (change_indices[0] + context + 1).min(raw_lines.len());

    for &idx in &change_indices[1..] {
        let next_start = idx.saturating_sub(context);
        let next_end = (idx + context + 1).min(raw_lines.len());
        if next_start <= cur_end {
            cur_end = cur_end.max(next_end);
        } else {
            groups.push((cur_start, cur_end));
            cur_start = next_start;
            cur_end = next_end;
        }
    }
    groups.push((cur_start, cur_end));

    groups
        .into_iter()
        .map(|(start, end)| build_single_hunk(&raw_lines[start..end]))
        .collect()
}

fn build_single_hunk(slice: &[RawDiffLine]) -> DiffHunk {
    let mut old_count = 0u32;
    let mut new_count = 0u32;
    let mut first_old: Option<u32> = None;
    let mut first_new: Option<u32> = None;

    let mut lines: Vec<DiffLine> = slice
        .iter()
        .map(|r| {
            let kind = match r.op {
                EditOp::Equal => {
                    old_count += 1;
                    new_count += 1;
                    if first_old.is_none() {
                        first_old = Some(r.old_line);
                    }
                    if first_new.is_none() {
                        first_new = Some(r.new_line);
                    }
                    " "
                }
                EditOp::Delete => {
                    old_count += 1;
                    if first_old.is_none() {
                        first_old = Some(r.old_line);
                    }
                    "-"
                }
                EditOp::Insert => {
                    new_count += 1;
                    if first_new.is_none() {
                        first_new = Some(r.new_line);
                    }
                    "+"
                }
            };
            DiffLine {
                kind: kind.to_string(),
                old_line: r.old_line,
                new_line: r.new_line,
                text: r.text.clone(),
                inline_spans: Vec::new(),
            }
        })
        .collect();

    annotate_inline_spans(&mut lines);

    let old_start = first_old.unwrap_or(0);
    let new_start = first_new.unwrap_or(0);
    let header = format!(
        "@@ -{},{} +{},{} @@",
        old_start, old_count, new_start, new_count
    );

    DiffHunk {
        header,
        old_start,
        old_count,
        new_start,
        new_count,
        lines,
    }
}

/// Annotates adjacent `-` / `+` line pairs with UTF-16 column inline change spans.
fn annotate_inline_spans(lines: &mut [DiffLine]) {
    let mut i = 0usize;
    while i < lines.len() {
        if lines[i].kind != "-" {
            i += 1;
            continue;
        }
        let del_start = i;
        while i < lines.len() && lines[i].kind == "-" {
            i += 1;
        }
        let del_end = i;
        let add_start = i;
        while i < lines.len() && lines[i].kind == "+" {
            i += 1;
        }
        let add_end = i;

        let pair_count = (del_end - del_start).min(add_end - add_start);
        for offset in 0..pair_count {
            let (old_spans, new_spans) =
                compute_inline_pair(&lines[del_start + offset].text, &lines[add_start + offset].text);
            lines[del_start + offset].inline_spans = old_spans;
            lines[add_start + offset].inline_spans = new_spans;
        }
    }
}

fn compute_inline_pair(old_text: &str, new_text: &str) -> (Vec<InlineSpan>, Vec<InlineSpan>) {
    let old_units: Vec<u16> = old_text.encode_utf16().collect();
    let new_units: Vec<u16> = new_text.encode_utf16().collect();

    if old_units.is_empty() && new_units.is_empty() {
        return (Vec::new(), Vec::new());
    }

    let mut prefix = 0usize;
    let min_len = old_units.len().min(new_units.len());
    while prefix < min_len && old_units[prefix] == new_units[prefix] {
        prefix += 1;
    }

    let mut suffix = 0usize;
    while suffix < (old_units.len() - prefix).min(new_units.len() - prefix)
        && old_units[old_units.len() - 1 - suffix] == new_units[new_units.len() - 1 - suffix]
    {
        suffix += 1;
    }

    let old_end = old_units.len() - suffix;
    let new_end = new_units.len() - suffix;

    let old_spans = if old_end > prefix {
        vec![InlineSpan {
            start_col: prefix as u32,
            end_col: old_end as u32,
        }]
    } else {
        Vec::new()
    };

    let new_spans = if new_end > prefix {
        vec![InlineSpan {
            start_col: prefix as u32,
            end_col: new_end as u32,
        }]
    } else {
        Vec::new()
    };

    (old_spans, new_spans)
}
