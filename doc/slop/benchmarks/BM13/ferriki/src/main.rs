//! Tokenizes files with ferriki-textmate under the grammars and theme in
//! ASSETS, and writes the same files as shiki_tok.ts.
//! Usage: fer_tok ASSETS LIST OUTDIR      (LIST: lang \t path \t out_name)
//! Environment: LINE_MS (default 500; 0 for none), KEEP (keep every line's
//! state), MODE (ferriki's RegexMode: off, auto, eager; default prepared).
use std::collections::HashMap;
use std::fmt::Write as _;
use std::time::Instant;
use std::{env, fs};

use ferriki_textmate::{
    EncodedTokenAttributes, GrammarConfiguration, RawTheme, RegexMode, SyncRegistry,
    parse_raw_grammar,
};

const MAX_LINE_CHARS: usize = 20000;

fn main() {
    let args: Vec<String> = env::args().collect();
    let (assets, list, outdir) = (&args[1], &args[2], &args[3]);
    let line_ms: u64 = env::var("LINE_MS").ok().map_or(500, |v| v.parse().unwrap());
    let keep = env::var_os("KEEP").is_some();

    let mode = match env::var("MODE").as_deref() {
        Ok("off") => RegexMode::Off,
        Ok("auto") => RegexMode::Auto,
        Ok("eager") => RegexMode::Eager,
        _ => RegexMode::Prepared,
    };
    let init = Instant::now();
    // As shiki's normalizeTheme(): the editor colors become the first,
    // scope-less rule.
    let theme: serde_json::Value =
        serde_json::from_slice(&fs::read(format!("{assets}/themes/one-monokai.json")).unwrap())
            .unwrap();
    let mut settings = vec![serde_json::json!({"settings": {
        "foreground": theme["colors"]["editor.foreground"],
        "background": theme["colors"]["editor.background"],
    }})];
    settings.extend(theme["tokenColors"].as_array().unwrap().iter().cloned());
    let raw_theme: RawTheme =
        serde_json::from_value(serde_json::json!({"settings": settings})).unwrap();
    let mut registry = SyncRegistry::new(Some(raw_theme), None).unwrap();

    // name -> scope name; target scope -> scope names of its injectors.
    let mut scope_of: HashMap<String, String> = HashMap::new();
    let mut injectors: HashMap<String, Vec<String>> = HashMap::new();
    let mut raws = Vec::new();
    let mut names: Vec<String> = fs::read_dir(format!("{assets}/grammars"))
        .unwrap()
        .map(|e| e.unwrap().file_name().into_string().unwrap())
        .collect();
    names.sort();
    for file in &names {
        let text = fs::read_to_string(format!("{assets}/grammars/{file}")).unwrap();
        let json: serde_json::Value = serde_json::from_str(&text).unwrap();
        let scope = json["scopeName"].as_str().unwrap().to_owned();
        scope_of.insert(
            file.strip_suffix(".json").unwrap().to_owned(),
            scope.clone(),
        );
        for target in json["injectTo"].as_array().into_iter().flatten() {
            injectors
                .entry(target.as_str().unwrap().to_owned())
                .or_default()
                .push(scope.clone());
        }
        raws.push((
            scope,
            parse_raw_grammar(&text, Some(file)).unwrap_or_else(|e| panic!("{file}: {e}")),
        ));
    }
    for (scope, raw) in raws {
        // As shiki's Resolver.getInjections(): the injectors of every
        // dotted prefix of the scope name.
        let parts: Vec<&str> = scope.split('.').collect();
        let mut list = Vec::new();
        for i in 1..=parts.len() {
            list.extend(
                injectors
                    .get(&parts[..i].join("."))
                    .cloned()
                    .unwrap_or_default(),
            );
        }
        registry.add_grammar(raw, list);
    }
    let color_map = registry.get_color_map();
    eprintln!("init_ms={:.1}", init.elapsed().as_secs_f64() * 1e3);

    let mut summary = String::new();
    for row in fs::read_to_string(list).unwrap().lines() {
        let cols: Vec<&str> = row.split('\t').collect();
        let (lang, path, out_name) = (cols[0], cols[1], cols[2]);
        let text = String::from_utf8(fs::read(path).unwrap()).unwrap();
        let text = text.strip_prefix('\u{feff}').unwrap_or(&text);
        let mut lines: Vec<&str> = text.split('\n').collect();
        if lines.last() == Some(&"") {
            lines.pop();
        }
        let mut out = String::new();
        let mut state = None;
        let mut kept = Vec::new();
        let mut flagged = 0;
        let begin = Instant::now();
        // Inside the timer: the first call for a language compiles its rules.
        let grammar = registry
            .grammar_for_scope_name(
                &scope_of[lang],
                GrammarConfiguration::default().with_regex_mode(mode),
            )
            .unwrap()
            .unwrap();
        for raw in &lines {
            let line = raw.trim_end_matches('\r');
            if line.len() >= MAX_LINE_CHARS && line.encode_utf16().count() >= MAX_LINE_CHARS {
                out.push_str("null\n");
                continue;
            }
            let result = match grammar.tokenize_line2(line, state.clone(), line_ms) {
                Ok(result) => result,
                Err(e) => {
                    eprintln!("{path}: {e}");
                    flagged += 1;
                    out.push_str("\"timeout\"\n");
                    continue;
                }
            };
            if result.stopped_early {
                flagged += 1;
                out.push_str("\"timeout\"\n");
                continue;
            }
            state = Some(result.rule_stack);
            if keep {
                kept.push(state.clone());
            }
            let units = line.encode_utf16().count() as u32;
            let tokens = &result.tokens;
            let count = tokens.len() / 2;
            let mut last: Option<(u32, i32)> = None;
            let mut first = true;
            out.push('[');
            for i in 0..count {
                let start = tokens[2 * i];
                let next = if i + 1 < count {
                    tokens[2 * i + 2]
                } else {
                    units
                };
                if start == next {
                    continue;
                }
                let meta = EncodedTokenAttributes::new(tokens[2 * i + 1]);
                let style = (meta.foreground(), meta.font_style().bits());
                if last != Some(style) {
                    if !first {
                        out.push(',');
                    }
                    first = false;
                    let color = color_map[style.0 as usize].to_ascii_lowercase();
                    write!(
                        out,
                        "[{start},{},{}]",
                        serde_json::to_string(&color).unwrap(),
                        style.1
                    )
                    .unwrap();
                    last = Some(style);
                }
            }
            out.push_str("]\n");
        }
        let ms = begin.elapsed().as_secs_f64() * 1e3;
        if keep {
            let status = fs::read_to_string("/proc/self/status").unwrap();
            eprintln!(
                "kept={} {}",
                kept.len(),
                status.lines().find(|l| l.starts_with("VmRSS")).unwrap()
            );
            std::mem::forget(kept);
        }
        writeln!(
            summary,
            "{lang}\t{path}\t{}\t{ms:.1}\t{flagged}",
            lines.len()
        )
        .unwrap();
        fs::write(format!("{outdir}/{out_name}.jsonl"), out).unwrap();
    }
    fs::write(format!("{outdir}/summary.tsv"), summary).unwrap();
    let status = fs::read_to_string("/proc/self/status").unwrap();
    eprintln!(
        "{}",
        status.lines().find(|l| l.starts_with("VmHWM")).unwrap()
    );
}
