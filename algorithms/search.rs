use grep::regex::RegexMatcherBuilder;
use grep::searcher::{BinaryDetection, SearcherBuilder, Sink, SinkMatch};
use ignore::WalkBuilder;
use std::ffi::{CStr, CString};
use std::os::raw::{c_char, c_void};
use std::io;

// Callback signature for returning just file paths
type WalkCallback = extern "C" fn(*const c_char, *mut c_void);

// Callback signature for returning file paths, line numbers, and matching text snippets
type MatchCallback = extern "C" fn(*const c_char, u64, *const c_char, *mut c_void);

#[unsafe(no_mangle)]
pub extern "C" fn regexWalkDirectory(
    dir_path: *const c_char,
    custom_ignore_path: *const c_char,
    callback: WalkCallback,
    user_data: *mut c_void,
) {
    if dir_path.is_null() { return; }

    let dir = unsafe { CStr::from_ptr(dir_path) }.to_string_lossy();
    let mut builder = WalkBuilder::new(dir.as_ref());

    if !custom_ignore_path.is_null() {
        let custom = unsafe { CStr::from_ptr(custom_ignore_path) }.to_string_lossy();
        builder.add_custom_ignore_filename(custom.as_ref());
    }

    for result in builder.build() {
        if let Ok(entry) = result {
            if entry.file_type().map_or(false, |ft| ft.is_file()) {
                if let Some(path_str) = entry.path().to_str() {
                    if let Ok(c_str) = CString::new(path_str) {
                        callback(c_str.as_ptr(), user_data);
                    }
                }
            }
        }
    }
}

// A custom Sink that routes Ripgrep's matches to our C++ callback
struct CCallbackSink<'a> {
    path_c_str: &'a CString,
    callback: MatchCallback,
    user_data: *mut c_void,
}

impl<'a> Sink for CCallbackSink<'a> {
    type Error = io::Error;

    fn matched(&mut self, _searcher: &grep::searcher::Searcher, mat: &SinkMatch<'_>) -> Result<bool, Self::Error> {
        // Use mat.bytes() instead of mat.line() to get the raw byte slice of the match
        let line_text = String::from_utf8_lossy(mat.bytes());
        
        if let Ok(line_c_str) = CString::new(line_text.trim_end().as_bytes()) {
            (self.callback)(
                self.path_c_str.as_ptr(),
                mat.line_number().unwrap_or(0),
                line_c_str.as_ptr(),
                self.user_data,
            );
        }
        Ok(true) // Continue searching
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn regexSearchContents(
    dir_path: *const c_char,
    custom_ignore_path: *const c_char,
    query: *const c_char,
    callback: MatchCallback,
    user_data: *mut c_void,
) {
    if dir_path.is_null() || query.is_null() { return; }

    let dir = unsafe { CStr::from_ptr(dir_path) }.to_string_lossy();
    let query_str = unsafe { CStr::from_ptr(query) }.to_string_lossy();

    // Compile the Regex using Ripgrep's engine
    let matcher = match RegexMatcherBuilder::new().case_insensitive(true).build(query_str.as_ref()) {
        Ok(m) => m,
        Err(_) => return, // Invalid regex
    };

    let mut searcher = SearcherBuilder::new()
        .binary_detection(BinaryDetection::quit(b'\x00'))
        .line_number(true)
        .build();

    let mut builder = WalkBuilder::new(dir.as_ref());
    if !custom_ignore_path.is_null() {
        let custom = unsafe { CStr::from_ptr(custom_ignore_path) }.to_string_lossy();
        builder.add_custom_ignore_filename(custom.as_ref());
    }

    // Traverse directory and search matching files
    for result in builder.build() {
        if let Ok(entry) = result {
            if entry.file_type().map_or(false, |ft| ft.is_file()) {
                if let Some(path_str) = entry.path().to_str() {
                    if let Ok(path_c_str) = CString::new(path_str) {
                        let mut sink = CCallbackSink {
                            path_c_str: &path_c_str,
                            callback,
                            user_data,
                        };
                        let _ = searcher.search_path(&matcher, entry.path(), &mut sink);
                    }
                }
            }
        }
    }
}
