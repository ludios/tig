//! Tokenizes files with irosashi under the grammars and theme in ASSETS, and
//! writes the same files as shiki_tok.ts.  irosashi has no time limit per
//! line; the summary's last column counts the lines with a diagnostic.
//! Usage: iro_tok ASSETS LIST OUTDIR      (LIST: lang \t path \t out_name)
//! Environment: KEEP (keep every line's state, and report what that takes).
use std::collections::HashMap;
use std::fmt::Write as _;
use std::time::Instant;
use std::{env, fs};

use irosashi::{HighlighterBuilder, Session, TokenizeOptions};

const MAX_LINE_CHARS: usize = 20000;

fn main() {
    let args: Vec<String> = env::args().collect();
    let (assets, list, outdir) = (&args[1], &args[2], &args[3]);

    let init = Instant::now();
    let mut builder = HighlighterBuilder::without_bundled_assets();
    let mut names: Vec<String> = fs::read_dir(format!("{assets}/grammars"))
        .unwrap()
        .map(|e| e.unwrap().file_name().into_string().unwrap())
        .filter_map(|f| f.strip_suffix(".json").map(str::to_owned))
        .collect();
    names.sort();
    for name in &names {
        let json = fs::read(format!("{assets}/grammars/{name}.json")).unwrap();
        builder = match builder.grammar(name, json) {
            Ok(b) => b,
            Err(e) => panic!("grammar {name}: {e}"),
        };
    }
    let theme_json = fs::read(format!("{assets}/themes/one-monokai.json")).unwrap();
    let hl = builder
        .theme("one-monokai", theme_json)
        .unwrap()
        .build()
        .unwrap();
    let theme = hl.registry().theme("one-monokai").unwrap();
    eprintln!("init_ms={:.1}", init.elapsed().as_secs_f64() * 1e3);

    let mut sessions: HashMap<String, Session> = HashMap::new();
    let mut summary = String::new();
    for row in fs::read_to_string(list).unwrap().lines() {
        let cols: Vec<&str> = row.split('\t').collect();
        let (lang, path, out_name) = (cols[0], cols[1], cols[2]);
        let bytes = fs::read(path).unwrap();
        let text = String::from_utf8(bytes).unwrap();
        let text = text.strip_prefix('\u{feff}').unwrap_or(&text);
        let mut lines: Vec<&str> = text.split('\n').collect();
        if lines.last() == Some(&"") {
            lines.pop();
        }
        let mut out = String::new();
        let mut diagnostics = 0;
        let keep = env::var_os("KEEP").is_some();
        let mut kept = Vec::new();
        let begin = Instant::now();
        // Inside the timer: the first call for a language builds its session.
        if !sessions.contains_key(lang) {
            match hl.session(lang) {
                Ok(s) => sessions.insert(lang.to_owned(), s),
                Err(e) => {
                    eprintln!("no session for {lang}: {e}");
                    continue;
                }
            };
        }
        let session = sessions.get_mut(lang).unwrap();
        let mut state = session.initial_state();
        for (index, raw) in lines.iter().enumerate() {
            let line = raw.trim_end_matches('\r');
            if line.len() >= MAX_LINE_CHARS && line.encode_utf16().count() >= MAX_LINE_CHARS {
                out.push_str("null\n");
                continue;
            }
            let result =
                session.tokenize_line(line, &state, index == 0, TokenizeOptions::default());
            if result.diagnostic.is_some() {
                diagnostics += 1;
            }
            state = result.state;
            if keep {
                kept.push(state.clone());
            }
            // Byte offset -> UTF-16 offset, walking the line once.
            let mut chars = line.char_indices().peekable();
            let mut utf16 = 0usize;
            let mut last: Option<(String, u8)> = None;
            out.push('[');
            let mut first = true;
            for t in &result.tokens {
                if t.start >= t.end {
                    continue;
                }
                while let Some(&(at, c)) = chars.peek() {
                    if at >= t.start {
                        break;
                    }
                    utf16 += c.len_utf16();
                    chars.next();
                }
                let style = session.style(&theme, t.scopes);
                let color = theme
                    .color(style.color.unwrap_or(theme.default_foreground_id()))
                    .to_ascii_lowercase();
                let font = style.font_style.bits();
                if last.as_ref() != Some(&(color.clone(), font)) {
                    if !first {
                        out.push(',');
                    }
                    first = false;
                    write!(
                        out,
                        "[{utf16},{},{font}]",
                        serde_json::to_string(&color).unwrap()
                    )
                    .unwrap();
                    last = Some((color, font));
                }
            }
            out.push_str("]\n");
        }
        let ms = begin.elapsed().as_secs_f64() * 1e3;
        if keep {
            let mut distinct = 0usize;
            let mut frames = 0usize;
            let mut max_depth = 0usize;
            for (i, st) in kept.iter().enumerate() {
                max_depth = max_depth.max(st.depth());
                if i == 0 || !std::ptr::eq(st.frames().as_ptr(), kept[i - 1].frames().as_ptr()) {
                    distinct += 1;
                    frames += st.depth();
                }
            }
            let status = fs::read_to_string("/proc/self/status").unwrap();
            let rss = status
                .lines()
                .find(|l| l.starts_with("VmRSS"))
                .unwrap()
                .to_owned();
            eprintln!(
                "kept={} distinct_snapshots={distinct} frames_in_them={frames} max_depth={max_depth} frame_bytes={} {rss}",
                kept.len(),
                std::mem::size_of::<irosashi::StateStack>()
            );
            std::mem::forget(kept);
        }
        writeln!(
            summary,
            "{lang}\t{path}\t{}\t{ms:.1}\t{diagnostics}",
            lines.len()
        )
        .unwrap();
        fs::write(format!("{outdir}/{out_name}.jsonl"), out).unwrap();
    }
    fs::write(format!("{outdir}/summary.tsv"), summary).unwrap();
    let status = fs::read_to_string("/proc/self/status").unwrap();
    for l in status.lines().filter(|l| l.starts_with("VmHWM")) {
        eprintln!("{l}");
    }
}
