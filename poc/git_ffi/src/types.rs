use serde::Serialize;

/// Generic error payload returned across the C ABI when a call fails or panics.
#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ErrorResponse {
    pub ok: bool,
    pub error_message: String,
}

impl ErrorResponse {
    pub fn new(msg: impl Into<String>) -> Self {
        Self {
            ok: false,
            error_message: msg.into(),
        }
    }
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct BranchInfo {
    pub name: String,
    pub full_ref: String,
    pub oid: String,
    pub short_oid: String,
    pub is_head: bool,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct TagInfo {
    pub name: String,
    pub full_ref: String,
    pub oid: String,
    pub short_oid: String,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct InspectRepoResponse {
    pub ok: bool,
    pub is_git_repo: bool,
    pub head_ref: String,
    pub head_branch: String,
    pub head_oid: String,
    pub head_short_oid: String,
    pub is_detached: bool,
    pub is_unborn: bool,
    pub is_bare: bool,
    pub branches: Vec<BranchInfo>,
    pub tags: Vec<TagInfo>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub error_message: Option<String>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct CommitInfo {
    pub oid: String,
    pub short_oid: String,
    pub author_name: String,
    pub author_email: String,
    pub author_time_sec: i64,
    pub committer_name: String,
    pub committer_time_sec: i64,
    pub summary: String,
    pub message: String,
    pub parent_oids: Vec<String>,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ListCommitsResponse {
    pub ok: bool,
    pub has_more: bool,
    pub commits: Vec<CommitInfo>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub error_message: Option<String>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ChangedFileSummary {
    pub path: String,
    pub old_path: String,
    pub status: String,
    pub additions: u32,
    pub deletions: u32,
    pub is_binary: bool,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct CommitDetailResponse {
    pub ok: bool,
    pub commit: CommitInfo,
    pub files: Vec<ChangedFileSummary>,
    pub total_additions: u32,
    pub total_deletions: u32,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub error_message: Option<String>,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DiffRefsSummaryResponse {
    pub ok: bool,
    pub files: Vec<ChangedFileSummary>,
    pub total_additions: u32,
    pub total_deletions: u32,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub error_message: Option<String>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct InlineSpan {
    pub start_col: u32,
    pub end_col: u32,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DiffLine {
    pub kind: String,
    pub old_line: u32,
    pub new_line: u32,
    pub text: String,
    pub inline_spans: Vec<InlineSpan>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DiffHunk {
    pub header: String,
    pub old_start: u32,
    pub old_count: u32,
    pub new_start: u32,
    pub new_count: u32,
    pub lines: Vec<DiffLine>,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DiffFileResponse {
    pub ok: bool,
    pub path: String,
    pub old_path: String,
    pub status: String,
    pub old_oid: String,
    pub new_oid: String,
    pub is_binary: bool,
    pub truncated: bool,
    pub additions: u32,
    pub deletions: u32,
    pub hunks: Vec<DiffHunk>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub error_message: Option<String>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct WorkingTreeEntry {
    pub path: String,
    pub status: String,
    pub staged: bool,
    pub unstaged: bool,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct WorkingTreeStatusResponse {
    pub ok: bool,
    pub head_oid: String,
    pub truncated: bool,
    pub entries: Vec<WorkingTreeEntry>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub error_message: Option<String>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct GutterMarker {
    pub kind: String,
    pub start_line: u32,
    pub end_line: u32,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DiffWorkingFileResponse {
    pub ok: bool,
    pub path: String,
    pub status: String,
    pub is_binary: bool,
    pub additions: u32,
    pub deletions: u32,
    pub gutter_markers: Vec<GutterMarker>,
    pub hunks: Vec<DiffHunk>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub error_message: Option<String>,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ReadBlobResponse {
    pub ok: bool,
    pub exists: bool,
    pub is_binary: bool,
    pub oversize: bool,
    pub size_bytes: u64,
    pub oid: String,
    pub content_utf8: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub error_message: Option<String>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct BlameRangeItem {
    pub start_line: u32,
    pub line_count: u32,
    pub orig_start_line: u32,
    pub oid: String,
    pub short_oid: String,
    pub author_name: String,
    pub author_email: String,
    pub author_time_sec: i64,
    pub summary: String,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct BlameFileResponse {
    pub ok: bool,
    pub path: String,
    pub rev_oid: String,
    pub total_lines: u32,
    pub ranges: Vec<BlameRangeItem>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub error_message: Option<String>,
}
