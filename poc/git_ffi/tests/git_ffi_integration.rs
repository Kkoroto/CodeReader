use std::collections::BTreeMap;
use std::ffi::{CStr, CString};
use std::fs;
use std::os::raw::c_char;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::time::UNIX_EPOCH;

use codereader_git_ffi::{
    cr_git_blame_file, cr_git_diff_commit_file, cr_git_diff_refs, cr_git_diff_working_file,
    cr_git_ffi_abi_version, cr_git_free_string, cr_git_get_commit_detail, cr_git_inspect_repo,
    cr_git_list_commits, cr_git_read_blob_at_commit, cr_git_working_tree_status,
};
use serde_json::Value;
use tempfile::TempDir;

fn run_git(dir: &Path, args: &[&str]) -> String {
    let out = Command::new("git")
        .current_dir(dir)
        .args(args)
        .env("GIT_AUTHOR_NAME", "CodeReader Tester")
        .env("GIT_AUTHOR_EMAIL", "tester@codereader.dev")
        .env("GIT_COMMITTER_NAME", "CodeReader Tester")
        .env("GIT_COMMITTER_EMAIL", "tester@codereader.dev")
        .output()
        .expect("failed to execute git");
    assert!(
        out.status.success(),
        "git {:?} failed: stdout={}, stderr={}",
        args,
        String::from_utf8_lossy(&out.stdout),
        String::from_utf8_lossy(&out.stderr)
    );
    String::from_utf8_lossy(&out.stdout).trim().to_string()
}

fn cstr(s: &str) -> CString {
    CString::new(s).expect("CString::new failed")
}

unsafe fn take_json(ptr: *mut c_char) -> Value {
    assert!(!ptr.is_null(), "FFI returned NULL pointer");
    let raw = CStr::from_ptr(ptr)
        .to_str()
        .expect("FFI returned invalid UTF-8")
        .to_owned();
    cr_git_free_string(ptr);
    serde_json::from_str(&raw).unwrap_or_else(|e| panic!("invalid JSON ({e}): {raw}"))
}

fn snapshot_tree(dir: &Path) -> BTreeMap<PathBuf, (u64, u128)> {
    let mut map = BTreeMap::new();
    fn walk(base: &Path, cur: &Path, out: &mut BTreeMap<PathBuf, (u64, u128)>) {
        let mut entries: Vec<_> = fs::read_dir(cur)
            .expect("read_dir")
            .map(|e| e.expect("dir entry"))
            .collect();
        entries.sort_by_key(|e| e.file_name());
        for entry in entries {
            let p = entry.path();
            let rel = p.strip_prefix(base).expect("strip_prefix").to_path_buf();
            let meta = fs::symlink_metadata(&p).expect("symlink_metadata");
            if meta.is_dir() {
                walk(base, &p, out);
            } else {
                let mtime = meta
                    .modified()
                    .ok()
                    .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
                    .map(|d| d.as_nanos())
                    .unwrap_or(0);
                out.insert(rel, (meta.len(), mtime));
            }
        }
    }
    walk(dir, dir, &mut map);
    map
}

#[test]
fn test_all_eleven_ffi_functions_and_readonly_integrity() {
    assert_eq!(cr_git_ffi_abi_version(), 1);
    cr_git_free_string(std::ptr::null_mut());

    // 1. Non-git directory check
    let non_git = TempDir::new().expect("tempdir");
    let non_git_c = cstr(non_git.path().to_str().unwrap());
    let non_git_val = unsafe { take_json(cr_git_inspect_repo(non_git_c.as_ptr())) };
    assert_eq!(non_git_val["ok"], true);
    assert_eq!(non_git_val["isGitRepo"], false);

    // 2. NULL pointer & path traversal guard checks
    let null_err = unsafe { take_json(cr_git_inspect_repo(std::ptr::null())) };
    assert_eq!(null_err["ok"], false);
    assert!(null_err["errorMessage"].as_str().unwrap().contains("NULL"));

    // 3. Build rich multi-commit test repository
    let repo_dir = TempDir::new().expect("repo tempdir");
    let root = repo_dir.path();

    run_git(root, &["init", "-b", "main"]);
    run_git(root, &["config", "user.name", "CodeReader Tester"]);
    run_git(root, &["config", "user.email", "tester@codereader.dev"]);

    // Commit 1: initial files
    fs::create_dir_all(root.join("src")).unwrap();
    fs::create_dir_all(root.join("assets")).unwrap();
    fs::write(
        root.join("src/main.rs"),
        "fn main() {\n    let x = 1;\n    println!(\"{}\", x);\n}\n",
    )
    .unwrap();
    fs::write(root.join("old_name.txt"), "line one\nline two\nline three\n").unwrap();
    fs::write(root.join("to_delete.txt"), "goodbye\n").unwrap();
    run_git(root, &["add", "."]);
    run_git(root, &["commit", "-m", "Initial commit\n\nDetailed body line"]);
    let c1_oid = run_git(root, &["rev-parse", "HEAD"]);

    // Commit 2: modify src/main.rs + add binary blob + tag v0.1.0
    fs::write(
        root.join("src/main.rs"),
        "fn main() {\n    let x = 42;\n    let y = x + 1;\n    println!(\"{}\", y);\n}\n",
    )
    .unwrap();
    fs::write(root.join("assets/logo.bin"), b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR").unwrap();
    run_git(root, &["add", "."]);
    run_git(root, &["commit", "-m", "Update main and add binary asset"]);
    run_git(root, &["tag", "v0.1.0"]);
    let c2_oid = run_git(root, &["rev-parse", "HEAD"]);

    // Branch feature/test off c2 + Commit 3: rename old_name.txt -> renamed_name.txt
    run_git(root, &["checkout", "-b", "feature/test"]);
    run_git(root, &["mv", "old_name.txt", "renamed_name.txt"]);
    run_git(root, &["commit", "-m", "Rename old_name.txt to renamed_name.txt"]);
    let c3_oid = run_git(root, &["rev-parse", "HEAD"]);

    // Working-tree mutations:
    // - modify tracked src/main.rs (add line, modify line, delete? let's test ADD/MOD)
    fs::write(
        root.join("src/main.rs"),
        "// header comment\nfn main() {\n    let x = 99;\n    let y = x + 1;\n    println!(\"{}\", y);\n}\n",
    )
    .unwrap();
    // - delete tracked to_delete.txt
    fs::remove_file(root.join("to_delete.txt")).unwrap();
    // - staged new file
    fs::write(root.join("staged.txt"), "staged content\n").unwrap();
    run_git(root, &["add", "staged.txt"]);
    // - untracked file
    fs::write(root.join("untracked.txt"), "untracked line 1\nuntracked line 2\n").unwrap();

    // Snapshot .git before calling any FFI read-only functions
    let git_dir_before = snapshot_tree(&root.join(".git"));

    let root_c = cstr(root.to_str().unwrap());

    // Traversal guard test
    let bad_rel = cstr("../secret.txt");
    let c3_c = cstr(&c3_oid);
    let trav_err = unsafe {
        take_json(cr_git_read_blob_at_commit(
            root_c.as_ptr(),
            c3_c.as_ptr(),
            bad_rel.as_ptr(),
            0,
        ))
    };
    assert_eq!(trav_err["ok"], false);

    // 4. cr_git_inspect_repo
    let inspect = unsafe { take_json(cr_git_inspect_repo(root_c.as_ptr())) };
    assert_eq!(inspect["ok"], true);
    assert_eq!(inspect["isGitRepo"], true);
    assert_eq!(inspect["headBranch"], "feature/test");
    assert_eq!(inspect["headOid"], c3_oid);
    assert_eq!(inspect["isDetached"], false);
    assert_eq!(inspect["isUnborn"], false);
    assert!(inspect["branches"].as_array().unwrap().len() >= 2);
    assert_eq!(inspect["tags"][0]["name"], "v0.1.0");

    // 5. cr_git_list_commits (paginated + file-filtered)
    let page1 = unsafe {
        take_json(cr_git_list_commits(
            root_c.as_ptr(),
            std::ptr::null(),
            std::ptr::null(),
            0,
            2,
        ))
    };
    assert_eq!(page1["ok"], true);
    assert_eq!(page1["hasMore"], true);
    assert_eq!(page1["commits"].as_array().unwrap().len(), 2);

    let main_rel = cstr("src/main.rs");
    let filtered = unsafe {
        take_json(cr_git_list_commits(
            root_c.as_ptr(),
            std::ptr::null(),
            main_rel.as_ptr(),
            0,
            50,
        ))
    };
    assert_eq!(filtered["ok"], true);
    assert_eq!(filtered["hasMore"], false);
    assert_eq!(filtered["commits"].as_array().unwrap().len(), 2);

    // 6. cr_git_get_commit_detail (rename + binary)
    let detail_c3 = unsafe { take_json(cr_git_get_commit_detail(root_c.as_ptr(), c3_c.as_ptr())) };
    assert_eq!(detail_c3["ok"], true);
    assert_eq!(detail_c3["files"][0]["status"], "R");
    assert_eq!(detail_c3["files"][0]["path"], "renamed_name.txt");
    assert_eq!(detail_c3["files"][0]["oldPath"], "old_name.txt");

    let c2_c = cstr(&c2_oid);
    let detail_c2 = unsafe { take_json(cr_git_get_commit_detail(root_c.as_ptr(), c2_c.as_ptr())) };
    assert_eq!(detail_c2["ok"], true);
    let bin_entry = detail_c2["files"]
        .as_array()
        .unwrap()
        .iter()
        .find(|f| f["path"] == "assets/logo.bin")
        .expect("binary file missing in commit detail");
    assert_eq!(bin_entry["isBinary"], true);

    // 7. cr_git_diff_commit_file (hunks + inlineSpans)
    let diff_c2_main = unsafe {
        take_json(cr_git_diff_commit_file(
            root_c.as_ptr(),
            c2_c.as_ptr(),
            main_rel.as_ptr(),
            3,
        ))
    };
    assert_eq!(diff_c2_main["ok"], true);
    assert_eq!(diff_c2_main["status"], "M");
    assert_eq!(diff_c2_main["isBinary"], false);
    assert!(diff_c2_main["additions"].as_u64().unwrap() >= 2);
    assert!(diff_c2_main["deletions"].as_u64().unwrap() >= 1);
    let hunks = diff_c2_main["hunks"].as_array().unwrap();
    assert!(!hunks.is_empty());
    assert!(hunks[0]["header"].as_str().unwrap().starts_with("@@ "));
    let lines = hunks[0]["lines"].as_array().unwrap();
    assert!(lines
        .iter()
        .any(|l| !l["inlineSpans"].as_array().unwrap().is_empty()));

    // 8. cr_git_diff_refs (both summary and file mode)
    let base_c = cstr("main");
    let target_c = cstr("feature/test");
    let diff_summary = unsafe {
        take_json(cr_git_diff_refs(
            root_c.as_ptr(),
            base_c.as_ptr(),
            target_c.as_ptr(),
            std::ptr::null(),
            3,
        ))
    };
    assert_eq!(diff_summary["ok"], true);
    assert_eq!(diff_summary["files"].as_array().unwrap().len(), 1);
    assert_eq!(diff_summary["files"][0]["status"], "R");

    let renamed_c = cstr("renamed_name.txt");
    let diff_ref_file = unsafe {
        take_json(cr_git_diff_refs(
            root_c.as_ptr(),
            base_c.as_ptr(),
            target_c.as_ptr(),
            renamed_c.as_ptr(),
            3,
        ))
    };
    assert_eq!(diff_ref_file["ok"], true);
    assert_eq!(diff_ref_file["status"], "R");

    // 9. cr_git_working_tree_status
    let wt_status = unsafe { take_json(cr_git_working_tree_status(root_c.as_ptr(), 100)) };
    assert_eq!(wt_status["ok"], true);
    assert_eq!(wt_status["headOid"], c3_oid);
    let entries = wt_status["entries"].as_array().unwrap();
    let find_entry = |p: &str| entries.iter().find(|e| e["path"] == p).cloned();
    assert_eq!(find_entry("src/main.rs").unwrap()["status"], "M");
    assert_eq!(find_entry("src/main.rs").unwrap()["unstaged"], true);
    assert_eq!(find_entry("to_delete.txt").unwrap()["status"], "D");
    assert_eq!(find_entry("staged.txt").unwrap()["status"], "A");
    assert_eq!(find_entry("staged.txt").unwrap()["staged"], true);
    assert_eq!(find_entry("untracked.txt").unwrap()["status"], "U");

    // 10. cr_git_diff_working_file (gutterMarkers + hunks)
    let wt_diff_main =
        unsafe { take_json(cr_git_diff_working_file(root_c.as_ptr(), main_rel.as_ptr(), 3)) };
    assert_eq!(wt_diff_main["ok"], true);
    assert_eq!(wt_diff_main["status"], "M");
    let markers = wt_diff_main["gutterMarkers"].as_array().unwrap();
    assert!(markers.iter().any(|m| m["kind"] == "ADD"));
    assert!(markers.iter().any(|m| m["kind"] == "MOD"));

    let untracked_c = cstr("untracked.txt");
    let wt_diff_untracked = unsafe {
        take_json(cr_git_diff_working_file(
            root_c.as_ptr(),
            untracked_c.as_ptr(),
            3,
        ))
    };
    assert_eq!(wt_diff_untracked["ok"], true);
    assert_eq!(wt_diff_untracked["status"], "U");
    assert_eq!(wt_diff_untracked["additions"], 2);

    // 11. cr_git_read_blob_at_commit
    let c1_c = cstr(&c1_oid);
    let blob_c1 = unsafe {
        take_json(cr_git_read_blob_at_commit(
            root_c.as_ptr(),
            c1_c.as_ptr(),
            main_rel.as_ptr(),
            0,
        ))
    };
    assert_eq!(blob_c1["ok"], true);
    assert_eq!(blob_c1["exists"], true);
    assert_eq!(blob_c1["isBinary"], false);
    assert_eq!(blob_c1["oversize"], false);
    assert!(blob_c1["contentUtf8"].as_str().unwrap().contains("let x = 1;"));

    let blob_oversize = unsafe {
        take_json(cr_git_read_blob_at_commit(
            root_c.as_ptr(),
            c1_c.as_ptr(),
            main_rel.as_ptr(),
            5,
        ))
    };
    assert_eq!(blob_oversize["ok"], true);
    assert_eq!(blob_oversize["oversize"], true);
    assert_eq!(blob_oversize["contentUtf8"], "");

    let missing_c = cstr("does_not_exist.txt");
    let blob_missing = unsafe {
        take_json(cr_git_read_blob_at_commit(
            root_c.as_ptr(),
            c1_c.as_ptr(),
            missing_c.as_ptr(),
            0,
        ))
    };
    assert_eq!(blob_missing["ok"], true);
    assert_eq!(blob_missing["exists"], false);

    // 12. cr_git_blame_file
    let blame = unsafe {
        take_json(cr_git_blame_file(
            root_c.as_ptr(),
            std::ptr::null(),
            main_rel.as_ptr(),
            0,
        ))
    };
    assert_eq!(blame["ok"], true);
    assert_eq!(blame["revOid"], c3_oid);
    assert_eq!(blame["totalLines"], 5);
    let ranges = blame["ranges"].as_array().unwrap();
    assert!(!ranges.is_empty());
    assert_eq!(ranges[0]["startLine"], 1);
    let covered_lines: u64 = ranges
        .iter()
        .map(|r| r["lineCount"].as_u64().unwrap())
        .sum();
    assert_eq!(covered_lines, 5);

    // 13. Physical read-only integrity check on .git/
    let git_dir_after = snapshot_tree(&root.join(".git"));
    assert_eq!(
        git_dir_before, git_dir_after,
        ".git directory was modified during read-only FFI calls!"
    );
}
