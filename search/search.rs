use grep::regex::RegexMatcherBuilder;
use grep::searcher::{BinaryDetection, SearcherBuilder, Sink, SinkMatch};
use ignore::{DirEntry, WalkBuilder};
use std::ffi::{CStr, CString};
use std::io;
use std::os::raw::{c_char, c_void};
use std::path::Path;

type WalkCallback = extern "C" fn(*const c_char, *mut c_void);
type MatchCallback = extern "C" fn(*const c_char, u64, *const c_char, *mut c_void);

fn should_visit_entry(entry: &DirEntry) -> bool
{
    if entry.depth() == 0
    {
        return true;
    }

    let name = match entry.file_name().to_str() {
        Some(s) => s,
        None => return true,
    };

    if entry.file_type().map_or(false, |ft| ft.is_dir())
    {
        return !matches!(
            name,
            ".git" | ".jj" | ".hg" | ".svn" | ".cache" | ".spectre" | "node_modules" | "distribution"
        ) && !name.starts_with("bazel-");
    }

    !matches!(name, "spectre.index")
}

fn configure_walk_builder(dir: &str, custom_ignore_path: *const c_char) -> WalkBuilder
{
    let mut builder = WalkBuilder::new(dir);
    builder.hidden(false);

    let spectre_ignore = Path::new(dir).join(".spectre").join(".spectreignore");
    let mut override_applied = false;

    if !custom_ignore_path.is_null()
    {
        let custom = unsafe
        { CStr::from_ptr(custom_ignore_path) }.to_string_lossy();
        let custom_str = custom.as_ref();
        if !custom_str.is_empty()
        {
            if custom_str.contains('/') || custom_str.contains('\\')
            {
                if Path::new(custom_str).is_file()
                {
                    builder
                        .git_ignore(false)
                        .git_global(false)
                        .git_exclude(false);

                    let _ = builder.add_ignore(custom_str);
                    override_applied = true;
                }
            } else
            {
                builder.add_custom_ignore_filename(custom_str);
            }
        }
    }

    if !override_applied
    {
        if spectre_ignore.is_file()
        {
            builder
                .git_ignore(false)
                .git_global(false)
                .git_exclude(false);

            let _ = builder.add_ignore(&spectre_ignore);
        } else
        {
            builder
                .git_ignore(true)
                .git_global(true)
                .git_exclude(true);
        }
    }

    builder.filter_entry(should_visit_entry);
    builder
}

#[unsafe(no_mangle)]
pub extern "C" fn regexWalkDirectory(
    dir_path: *const c_char,
    custom_ignore_path: *const c_char,
    callback: WalkCallback,
    user_data: *mut c_void)
{
    if dir_path.is_null()
    {
        return;
    }

    let dir = unsafe
    { CStr::from_ptr(dir_path) }.to_string_lossy();
    let builder = configure_walk_builder(dir.as_ref(), custom_ignore_path);

    for result in builder.build()
    {
        if let Ok(entry) = result
        {
            if entry.file_type().map_or(false, |ft| ft.is_file())
            {
                if let Some(path_str) = entry.path().to_str()
                {
                    if let Ok(c_str) = CString::new(path_str)
                    {
                        callback(c_str.as_ptr(), user_data);
                    }
                }
            }
        }
    }
}

struct CCallbackSink<'a>
{
    path_c_str: &'a CString,
    callback: MatchCallback,
    user_data: *mut c_void,
}

impl<'a> Sink for CCallbackSink<'a>
{
    type Error = io::Error;

    fn matched(&mut self, _searcher: &grep::searcher::Searcher, mat: &SinkMatch<'_>) -> Result<bool, Self::Error>
    {
        let line_text = String::from_utf8_lossy(mat.bytes());

        if let Ok(line_c_str) = CString::new(line_text.trim_end().as_bytes())
        {
            (self.callback)(
                self.path_c_str.as_ptr(),
                mat.line_number().unwrap_or(0),
                line_c_str.as_ptr(),
                self.user_data);
        }
        Ok(true)
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn regexSearchContents(
    dir_path: *const c_char,
    custom_ignore_path: *const c_char,
    query: *const c_char,
    callback: MatchCallback,
    user_data: *mut c_void)
{
    if dir_path.is_null() || query.is_null()
    {
        return;
    }

    let dir = unsafe
    { CStr::from_ptr(dir_path) }.to_string_lossy();
    let query_str = unsafe
    { CStr::from_ptr(query) }.to_string_lossy();

    let matcher = match RegexMatcherBuilder::new()
        .case_insensitive(true)
        .build(query_str.as_ref())
    {
        Ok(m) => m,
        Err(_) => return,
    };

    let mut searcher = SearcherBuilder::new()
        .binary_detection(BinaryDetection::quit(b'\x00'))
        .line_number(true)
        .build();

    let builder = configure_walk_builder(dir.as_ref(), custom_ignore_path);

    for result in builder.build()
    {
        if let Ok(entry) = result
        {
            if entry.file_type().map_or(false, |ft| ft.is_file())
            {
                if let Some(path_str) = entry.path().to_str()
                {
                    if let Ok(path_c_str) = CString::new(path_str)
                    {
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