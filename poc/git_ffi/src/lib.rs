mod blame;
mod diff;
mod repo;
mod status;
mod types;

use std::ffi::{CStr, CString};
use std::os::raw::c_char;
use std::panic::{catch_unwind, AssertUnwindSafe};

use serde::Serialize;

use crate::types::ErrorResponse;

pub const CR_GIT_FFI_ABI_VERSION: u32 = 1;

fn to_c_string_json<T: Serialize>(value: &T) -> *mut c_char {
    let json = match serde_json::to_string(value) {
        Ok(s) => s,
        Err(e) => format!(
            r#"{{"ok":false,"errorMessage":"JSON serialization error: {}"}}"#,
            e.to_string().replace('"', "'")
        ),
    };
    let sanitized = if json.contains('\0') {
        json.replace('\0', "")
    } else {
        json
    };
    match CString::new(sanitized) {
        Ok(cstr) => cstr.into_raw(),
        Err(_) => CString::new(r#"{"ok":false,"errorMessage":"CString conversion error"}"#)
            .expect("static JSON string contains no interior NUL")
            .into_raw(),
    }
}

fn err_ptr(msg: impl Into<String>) -> *mut c_char {
    to_c_string_json(&ErrorResponse::new(msg))
}

unsafe fn parse_required_str<'a>(ptr: *const c_char, name: &str) -> Result<&'a str, String> {
    if ptr.is_null() {
        return Err(format!("{name} must not be NULL"));
    }
    CStr::from_ptr(ptr)
        .to_str()
        .map_err(|_| format!("{name} is not valid UTF-8"))
}

unsafe fn parse_optional_str<'a>(ptr: *const c_char, name: &str) -> Result<Option<&'a str>, String> {
    if ptr.is_null() {
        return Ok(None);
    }
    let s = CStr::from_ptr(ptr)
        .to_str()
        .map_err(|_| format!("{name} is not valid UTF-8"))?;
    if s.is_empty() {
        Ok(None)
    } else {
        Ok(Some(s))
    }
}

fn ffi_guard<F, T>(f: F) -> *mut c_char
where
    F: FnOnce() -> Result<T, String>,
    T: Serialize,
{
    match catch_unwind(AssertUnwindSafe(f)) {
        Ok(Ok(val)) => to_c_string_json(&val),
        Ok(Err(msg)) => err_ptr(msg),
        Err(payload) => {
            let msg = if let Some(s) = payload.downcast_ref::<&str>() {
                format!("internal panic: {s}")
            } else if let Some(s) = payload.downcast_ref::<String>() {
                format!("internal panic: {s}")
            } else {
                "internal panic in codereader_git_ffi".to_string()
            };
            err_ptr(msg)
        }
    }
}

/// Returns CR_GIT_FFI_ABI_VERSION (1).
#[no_mangle]
pub extern "C" fn cr_git_ffi_abi_version() -> u32 {
    CR_GIT_FFI_ABI_VERSION
}

/// Releases a UTF-8 JSON string returned by any `cr_git_*` function. Safe to call with NULL.
#[no_mangle]
pub extern "C" fn cr_git_free_string(ptr: *mut c_char) {
    if ptr.is_null() {
        return;
    }
    let _ = catch_unwind(AssertUnwindSafe(|| unsafe {
        drop(CString::from_raw(ptr));
    }));
}

#[no_mangle]
pub extern "C" fn cr_git_inspect_repo(root_path: *const c_char) -> *mut c_char {
    ffi_guard(|| {
        let root = unsafe { parse_required_str(root_path, "root_path") }?;
        repo::inspect_repo(root)
    })
}

#[no_mangle]
pub extern "C" fn cr_git_list_commits(
    root_path: *const c_char,
    ref_or_oid: *const c_char,
    rel_file_path_or_null: *const c_char,
    skip: u32,
    limit: u32,
) -> *mut c_char {
    ffi_guard(|| {
        let root = unsafe { parse_required_str(root_path, "root_path") }?;
        let rev = unsafe { parse_optional_str(ref_or_oid, "ref_or_oid") }?;
        let rel_path =
            unsafe { parse_optional_str(rel_file_path_or_null, "rel_file_path_or_null") }?;
        repo::list_commits(root, rev, rel_path, skip, limit)
    })
}

#[no_mangle]
pub extern "C" fn cr_git_get_commit_detail(
    root_path: *const c_char,
    commit_oid: *const c_char,
) -> *mut c_char {
    ffi_guard(|| {
        let root = unsafe { parse_required_str(root_path, "root_path") }?;
        let oid = unsafe { parse_required_str(commit_oid, "commit_oid") }?;
        repo::get_commit_detail(root, oid)
    })
}

#[no_mangle]
pub extern "C" fn cr_git_diff_commit_file(
    root_path: *const c_char,
    commit_oid: *const c_char,
    rel_path: *const c_char,
    context_lines: u32,
) -> *mut c_char {
    ffi_guard(|| {
        let root = unsafe { parse_required_str(root_path, "root_path") }?;
        let oid = unsafe { parse_required_str(commit_oid, "commit_oid") }?;
        let path = unsafe { parse_required_str(rel_path, "rel_path") }?;
        repo::diff_commit_file(root, oid, path, context_lines)
    })
}

#[no_mangle]
pub extern "C" fn cr_git_diff_refs(
    root_path: *const c_char,
    base_ref_or_oid: *const c_char,
    target_ref_or_oid: *const c_char,
    rel_path_or_null: *const c_char,
    context_lines: u32,
) -> *mut c_char {
    match catch_unwind(AssertUnwindSafe(|| {
        let root = unsafe { parse_required_str(root_path, "root_path") }?;
        let base_ref = unsafe { parse_required_str(base_ref_or_oid, "base_ref_or_oid") }?;
        let target_ref = unsafe { parse_required_str(target_ref_or_oid, "target_ref_or_oid") }?;
        let rel_path = unsafe { parse_optional_str(rel_path_or_null, "rel_path_or_null") }?;

        match rel_path {
            None => repo::diff_refs_summary(root, base_ref, target_ref)
                .map(|r| to_c_string_json(&r)),
            Some(path) => repo::diff_refs_file(root, base_ref, target_ref, path, context_lines)
                .map(|r| to_c_string_json(&r)),
        }
    })) {
        Ok(Ok(ptr)) => ptr,
        Ok(Err(msg)) => err_ptr(msg),
        Err(_) => err_ptr("internal panic in cr_git_diff_refs"),
    }
}

#[no_mangle]
pub extern "C" fn cr_git_working_tree_status(
    root_path: *const c_char,
    max_entries: u32,
) -> *mut c_char {
    ffi_guard(|| {
        let root = unsafe { parse_required_str(root_path, "root_path") }?;
        status::working_tree_status(root, max_entries)
    })
}

#[no_mangle]
pub extern "C" fn cr_git_diff_working_file(
    root_path: *const c_char,
    rel_path: *const c_char,
    context_lines: u32,
) -> *mut c_char {
    ffi_guard(|| {
        let root = unsafe { parse_required_str(root_path, "root_path") }?;
        let path = unsafe { parse_required_str(rel_path, "rel_path") }?;
        status::diff_working_file(root, path, context_lines)
    })
}

#[no_mangle]
pub extern "C" fn cr_git_read_blob_at_commit(
    root_path: *const c_char,
    commit_oid: *const c_char,
    rel_path: *const c_char,
    max_bytes: u64,
) -> *mut c_char {
    ffi_guard(|| {
        let root = unsafe { parse_required_str(root_path, "root_path") }?;
        let oid = unsafe { parse_required_str(commit_oid, "commit_oid") }?;
        let path = unsafe { parse_required_str(rel_path, "rel_path") }?;
        repo::read_blob_at_commit(root, oid, path, max_bytes)
    })
}

#[no_mangle]
pub extern "C" fn cr_git_blame_file(
    root_path: *const c_char,
    rev_or_null: *const c_char,
    rel_path: *const c_char,
    max_commits: u32,
) -> *mut c_char {
    ffi_guard(|| {
        let root = unsafe { parse_required_str(root_path, "root_path") }?;
        let rev = unsafe { parse_optional_str(rev_or_null, "rev_or_null") }?;
        let path = unsafe { parse_required_str(rel_path, "rel_path") }?;
        blame::blame_file(root, rev, path, max_commits)
    })
}
