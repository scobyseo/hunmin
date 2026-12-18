// SPDX-License-Identifier: LGPL-2.1-or-later
//
// hanja-prefix: the corpus/prefix measurement loop of tools/measure-hanja-prefix.py,
// native (issue #408). Python keeps the report schema, provenance meta, selfcheck
// and --verify engine cross-check; this binary reads the same JSON tables and
// corpus and returns the aggregate counters in the Stats field names.

use serde_json::{json, Value};
use std::collections::{BTreeMap, HashMap, HashSet};
use std::fs::File;
use std::io::{BufRead, BufReader};
use std::path::Path;

#[derive(Default)]
struct Stats {
    rows: u64,
    tokens: i64,
    excluded_forms: u64,
    excluded_tokens: i64,
    single_forms: u64,
    single_tokens: i64,
    single_covered_tokens: i64,
    multi_forms: u64,
    multi_tokens: i64,
    exact_forms: u64,
    exact_tokens: i64,
    exact_idiom_tokens: i64,
    oov_forms: u64,
    oov_tokens: i64,
    prefix_forms: u64,
    prefix_tokens: i64,
    prefix_len_sum_w: i64,
    prefix_len_sum_f: i64,
    prefix_len_hist: BTreeMap<u64, i64>,
    baseline_sum_w: i64,
    baseline_sum_f: i64,
    greedy_sum_w: i64,
    greedy_sum_f: i64,
    optimal_sum_w: i64,
    optimal_sum_f: i64,
    greedy_eq_opt_tokens: i64,
    savings_hist: BTreeMap<i64, i64>,
    zero_baseline_tokens: i64,
    new_coverage_tokens: i64,
    base_pos_tokens: i64,
    base_pos_b_sum_w: i64,
    base_pos_g_sum_w: i64,
    base_cand_sum_w: i64,
    base_overpage_w: i64,
    greedy_cand_sum_w: i64,
    greedy_overpage_w: i64,
    greedy_rounds_w: i64,
    g_word_rounds_w: i64,
    g_word_cand_sum_w: i64,
    g_word_overpage_w: i64,
    g_hanja_rounds_w: i64,
    g_hanja_cand_sum_w: i64,
    g_hanja_overpage_w: i64,
    examples: Vec<Value>,
}

struct Tables {
    words: HashMap<String, i64>,
    idioms: HashMap<String, i64>,
    hanja: HashMap<String, i64>,
    krdict_entries: usize,
    krdict_excluded_keys: usize,
    idiom_entries: usize,
    hanja_entries: i64,
}

fn is_syllables(s: &str) -> bool {
    !s.is_empty()
        && s.chars()
            .all(|c| ('\u{AC00}'..='\u{D7A3}').contains(&c))
}

impl Tables {
    fn load(data_dir: &Path) -> Result<Self, String> {
        let kp = data_dir.join("krdict").join("krdict.json");
        let ip = data_dir.join("idioms").join("idioms.json");
        let hp = data_dir.join("hanja").join("hanja.json");
        let kd: Value = serde_json::from_str(
            &std::fs::read_to_string(&kp)
                .map_err(|e| format!("cannot read {}: {e}", kp.display()))?,
        )
        .map_err(|e| format!("cannot parse {}: {e}", kp.display()))?;
        let idl: Value = serde_json::from_str(
            &std::fs::read_to_string(&ip)
                .map_err(|e| format!("cannot read {}: {e}", ip.display()))?,
        )
        .map_err(|e| format!("cannot parse {}: {e}", ip.display()))?;
        let hd: Value = serde_json::from_str(
            &std::fs::read_to_string(&hp)
                .map_err(|e| format!("cannot read {}: {e}", hp.display()))?,
        )
        .map_err(|e| format!("cannot parse {}: {e}", hp.display()))?;

        let mut words: HashMap<String, i64> = HashMap::new();
        let mut keys: Vec<String> = Vec::new();
        if let Some(entries) = kd.get("entries").and_then(Value::as_array) {
            for e in entries {
                if let Some(ko) = e.get("ko").and_then(Value::as_str) {
                    keys.push(ko.to_string());
                    if is_syllables(ko) {
                        *words.entry(ko.to_string()).or_insert(0) += 1;
                    }
                }
            }
        }
        let krdict_entries = keys.len();
        let key_set: HashSet<&String> = keys.iter().collect();
        let krdict_excluded_keys = key_set.len() - words.len();

        let mut idioms: HashMap<String, i64> = HashMap::new();
        let mut idiom_entries = 0usize;
        if let Some(entries) = idl.get("entries").and_then(Value::as_array) {
            idiom_entries = entries.len();
            for e in entries {
                if let Some(reading) = e.get("reading").and_then(Value::as_str) {
                    if reading.chars().count() >= 4 && is_syllables(reading) {
                        *idioms.entry(reading.to_string()).or_insert(0) += 1;
                    }
                }
            }
        }

        let mut hanja: HashMap<String, i64> = HashMap::new();
        let mut hanja_entries: i64 = 0;
        if let Some(obj) = hd.get("entries").and_then(Value::as_object) {
            for (k, v) in obj {
                let n = v.as_array().map(|a| a.len()).unwrap_or(0) as i64;
                hanja.insert(k.clone(), n);
                hanja_entries += n;
            }
        }
        Ok(Tables {
            words,
            idioms,
            hanja,
            krdict_entries,
            krdict_excluded_keys,
            idiom_entries,
            hanja_entries,
        })
    }

    fn hit(&self, key: &str) -> bool {
        self.words.contains_key(key)
            || (key.chars().count() >= 4 && self.idioms.contains_key(key))
    }

    fn ncands(&self, key: &str) -> i64 {
        self.words.get(key).copied().unwrap_or(0)
            + self.idioms.get(key).copied().unwrap_or(0)
    }

    fn longest(&self, chars: &[char], pos: usize, proper: bool) -> usize {
        let n = chars.len();
        if pos >= n {
            return 0;
        }
        let hi = n - pos - if proper { 1 } else { 0 };
        if hi < 2 {
            return 0;
        }
        for l in (2..=hi).rev() {
            let sub: String = chars[pos..pos + l].iter().collect();
            if self.hit(&sub) {
                return l;
            }
        }
        0
    }
}

fn greedy_segments(
    t: &Tables,
    chars: &[char],
) -> Vec<(usize, &'static str, i64, i64)> {
    let mut segs = Vec::new();
    let mut pos = 0usize;
    let n = chars.len();
    while pos < n {
        let l = t.longest(chars, pos, false);
        if l > 0 {
            let key: String = chars[pos..pos + l].iter().collect();
            let kind = if t.words.contains_key(&key) {
                "word"
            } else {
                "idiom"
            };
            segs.push((l, kind, t.ncands(&key), 1));
            pos += l;
        } else {
            let ch = chars[pos].to_string();
            if let Some(&nc) = t.hanja.get(&ch) {
                segs.push((1, "hanja", nc, 1));
            } else {
                segs.push((1, "hangul", 0, 0));
            }
            pos += 1;
        }
    }
    segs
}

fn optimal_rounds(t: &Tables, chars: &[char]) -> i64 {
    let n = chars.len();
    let mut dp = vec![0i64; n + 1];
    for i in (0..n).rev() {
        let ch = chars[i].to_string();
        let mut best = dp[i + 1] + if t.hanja.contains_key(&ch) { 1 } else { 0 };
        for l in 2..=(n - i) {
            let sub: String = chars[i..i + l].iter().collect();
            if t.hit(&sub) {
                let cand = 1 + dp[i + l];
                if cand < best {
                    best = cand;
                }
            }
        }
        dp[i] = best;
    }
    dp[0]
}

impl Stats {
    fn observe(&mut self, t: &Tables, form: &str, count: i64) {
        self.rows += 1;
        self.tokens += count;
        if !is_syllables(form) {
            self.excluded_forms += 1;
            self.excluded_tokens += count;
            return;
        }
        let chars: Vec<char> = form.chars().collect();
        let n = chars.len();
        if n == 1 {
            self.single_forms += 1;
            self.single_tokens += count;
            if t.hanja.contains_key(form) || t.words.contains_key(form) {
                self.single_covered_tokens += count;
            }
            return;
        }
        self.multi_forms += 1;
        self.multi_tokens += count;
        if t.hit(form) {
            self.exact_forms += 1;
            self.exact_tokens += count;
            if !t.words.contains_key(form) {
                self.exact_idiom_tokens += count;
            }
            return;
        }
        self.oov_forms += 1;
        self.oov_tokens += count;
        let base = chars
            .iter()
            .filter(|ch| t.hanja.contains_key(&ch.to_string()))
            .count() as i64;
        self.baseline_sum_w += base * count;
        self.baseline_sum_f += base;
        if base == 0 {
            self.zero_baseline_tokens += count;
        } else {
            self.base_pos_tokens += count;
            self.base_pos_b_sum_w += base * count;
        }
        for ch in &chars {
            let key = ch.to_string();
            if let Some(&m) = t.hanja.get(&key) {
                if m > 0 {
                    self.base_cand_sum_w += m * count;
                    if m > 10 {
                        self.base_overpage_w += count;
                    }
                }
            }
        }
        let pl = t.longest(&chars, 0, true);
        if pl > 0 {
            let pl64 = pl as i64;
            self.prefix_forms += 1;
            self.prefix_tokens += count;
            self.prefix_len_sum_w += pl64 * count;
            self.prefix_len_sum_f += pl64;
            *self.prefix_len_hist.entry(pl as u64).or_insert(0) += count;
        }
        let segs = greedy_segments(t, &chars);
        let g: i64 = segs.iter().map(|s| s.3).sum();
        if base > 0 {
            self.base_pos_g_sum_w += g * count;
        }
        if base == 0 && g > 0 {
            self.new_coverage_tokens += count;
        }
        self.greedy_sum_w += g * count;
        self.greedy_sum_f += g;
        self.greedy_rounds_w += g * count;
        for (l, kind, nc, r) in &segs {
            if *r != 0 {
                self.greedy_cand_sum_w += *nc * count;
                if *nc > 10 {
                    self.greedy_overpage_w += count;
                }
                if *kind == "word" || *kind == "idiom" {
                    self.g_word_rounds_w += count;
                    self.g_word_cand_sum_w += *nc * count;
                    if *nc > 10 {
                        self.g_word_overpage_w += count;
                    }
                } else {
                    self.g_hanja_rounds_w += count;
                    self.g_hanja_cand_sum_w += *nc * count;
                    if *nc > 10 {
                        self.g_hanja_overpage_w += count;
                    }
                }
            }
            let _ = l;
        }
        let opt = optimal_rounds(t, &chars);
        self.optimal_sum_w += opt * count;
        self.optimal_sum_f += opt;
        if g == opt {
            self.greedy_eq_opt_tokens += count;
        }
        *self.savings_hist.entry(base - g).or_insert(0) += count;
        if pl > 0 && self.examples.len() < 25 {
            let segments: Vec<Value> = segs
                .iter()
                .map(|(l, k, nc, _)| {
                    json!({"len": l, "kind": k, "candidates": nc})
                })
                .collect();
            self.examples.push(json!({
                "form": form,
                "count": count,
                "syllables": n,
                "longest_proper_prefix": pl,
                "segments": segments,
                "baseline_rounds": base,
                "greedy_rounds": g,
                "optimal_rounds": opt,
            }));
        }
    }
}

fn strip_line_end(line: &str) -> &str {
    line.trim_end_matches('\n').trim_end_matches('\r')
}

fn parse_row(line: &str, fmt: &str) -> Option<(String, i64)> {
    let parts: Vec<&str> = strip_line_end(line).split('\t').collect();
    if parts.len() != 2 {
        return None;
    }
    let (cs, form) = if fmt == "count-form" {
        (parts[0], parts[1])
    } else {
        (parts[1], parts[0])
    };
    let count = cs.trim().parse::<i64>().ok()?;
    if count > 0 {
        Some((form.to_string(), count))
    } else {
        None
    }
}

fn run_measure(
    data_dir: &Path,
    corpus: &Path,
    format: &str,
    top: usize,
) -> Result<Value, String> {
    let tables = Tables::load(data_dir)?;
    let file = File::open(corpus)
        .map_err(|e| format!("cannot open {}: {e}", corpus.display()))?;
    let mut reader = BufReader::new(file);
    let mut first = String::new();
    let got = reader
        .read_line(&mut first)
        .map_err(|e| format!("cannot read {}: {e}", corpus.display()))?;
    if got == 0 {
        return Err(format!(
            "{}: first line is not two TAB fields: []",
            corpus.display()
        ));
    }
    let first_parts: Vec<&str> = strip_line_end(&first).split('\t').collect();
    if first_parts.len() != 2 {
        return Err(format!(
            "{}: first line is not two TAB fields: {:?}",
            corpus.display(),
            first_parts
        ));
    }
    let resolved = match format {
        "count-form" | "form-count" => format.to_string(),
        "auto" => {
            let a = first_parts[0].chars().all(|c| c.is_ascii_digit()) && !first_parts[0].is_empty();
            let b = first_parts[1].chars().all(|c| c.is_ascii_digit()) && !first_parts[1].is_empty();
            if a == b {
                return Err(format!(
                    "{}: cannot sniff orientation from {:?}; pass --format",
                    corpus.display(),
                    first_parts
                ));
            }
            if a {
                "count-form".to_string()
            } else {
                "form-count".to_string()
            }
        }
        other => return Err(format!("unknown format {other}")),
    };
    let mut stats = Stats::default();
    let mut seen = 0usize;
    if let Some((form, count)) = parse_row(&first, &resolved) {
        stats.observe(&tables, &form, count);
        seen += 1;
    }
    if !(top > 0 && seen >= top) {
        for line in reader.lines() {
            let line = line.map_err(|e| format!("cannot read {}: {e}", corpus.display()))?;
            if let Some((form, count)) = parse_row(&line, &resolved) {
                stats.observe(&tables, &form, count);
                seen += 1;
                if top > 0 && seen >= top {
                    break;
                }
            }
        }
    }
    let s = &stats;
    let mut prefix_hist = serde_json::Map::new();
    for (k, v) in &s.prefix_len_hist {
        prefix_hist.insert(k.to_string(), json!(v));
    }
    let mut savings_hist = serde_json::Map::new();
    for (k, v) in &s.savings_hist {
        savings_hist.insert(k.to_string(), json!(v));
    }
    Ok(json!({
        "format": resolved,
        "table": {
            "krdict_entries": tables.krdict_entries,
            "krdict_excluded_keys": tables.krdict_excluded_keys,
            "idiom_entries": tables.idiom_entries,
            "hanja_entries": tables.hanja_entries,
            "words_distinct": tables.words.len(),
            "idioms_distinct": tables.idioms.len(),
            "hanja_distinct": tables.hanja.len(),
        },
        "stats": {
            "rows": s.rows,
            "tokens": s.tokens,
            "excluded_forms": s.excluded_forms,
            "excluded_tokens": s.excluded_tokens,
            "single_forms": s.single_forms,
            "single_tokens": s.single_tokens,
            "single_covered_tokens": s.single_covered_tokens,
            "multi_forms": s.multi_forms,
            "multi_tokens": s.multi_tokens,
            "exact_forms": s.exact_forms,
            "exact_tokens": s.exact_tokens,
            "exact_idiom_tokens": s.exact_idiom_tokens,
            "oov_forms": s.oov_forms,
            "oov_tokens": s.oov_tokens,
            "prefix_forms": s.prefix_forms,
            "prefix_tokens": s.prefix_tokens,
            "prefix_len_sum_w": s.prefix_len_sum_w,
            "prefix_len_sum_f": s.prefix_len_sum_f,
            "prefix_len_hist": prefix_hist,
            "baseline_sum_w": s.baseline_sum_w,
            "baseline_sum_f": s.baseline_sum_f,
            "greedy_sum_w": s.greedy_sum_w,
            "greedy_sum_f": s.greedy_sum_f,
            "optimal_sum_w": s.optimal_sum_w,
            "optimal_sum_f": s.optimal_sum_f,
            "greedy_eq_opt_tokens": s.greedy_eq_opt_tokens,
            "savings_hist": savings_hist,
            "zero_baseline_tokens": s.zero_baseline_tokens,
            "new_coverage_tokens": s.new_coverage_tokens,
            "base_pos_tokens": s.base_pos_tokens,
            "base_pos_b_sum_w": s.base_pos_b_sum_w,
            "base_pos_g_sum_w": s.base_pos_g_sum_w,
            "base_cand_sum_w": s.base_cand_sum_w,
            "base_overpage_w": s.base_overpage_w,
            "greedy_cand_sum_w": s.greedy_cand_sum_w,
            "greedy_overpage_w": s.greedy_overpage_w,
            "greedy_rounds_w": s.greedy_rounds_w,
            "g_word_rounds_w": s.g_word_rounds_w,
            "g_word_cand_sum_w": s.g_word_cand_sum_w,
            "g_word_overpage_w": s.g_word_overpage_w,
            "g_hanja_rounds_w": s.g_hanja_rounds_w,
            "g_hanja_cand_sum_w": s.g_hanja_cand_sum_w,
            "g_hanja_overpage_w": s.g_hanja_overpage_w,
            "examples": s.examples,
        }
    }))
}

pub fn run(args: &[String]) -> Result<(), String> {
    let mut data = None;
    let mut corpus = None;
    let mut format = "auto".to_string();
    let mut top = 0usize;
    let mut i = 0;
    while i < args.len() {
        let a = args[i].as_str();
        let next = |i: &mut usize| -> Result<String, String> {
            *i += 1;
            if *i >= args.len() {
                return Err(format!("missing value for {a}"));
            }
            Ok(args[*i].clone())
        };
        match a {
            "--data" => data = Some(next(&mut i)?),
            "--corpus" => corpus = Some(next(&mut i)?),
            "--format" => format = next(&mut i)?,
            "--top" => {
                top = next(&mut i)?
                    .parse()
                    .map_err(|_| "--top wants an integer".to_string())?
            }
            other => return Err(format!("unknown argument {other}")),
        }
        i += 1;
    }
    let data = data.ok_or("--data is required")?;
    let corpus = corpus.ok_or("--corpus is required")?;
    let report = run_measure(Path::new(&data), Path::new(&corpus), &format, top)?;
    println!(
        "{}",
        serde_json::to_string(&report).map_err(|e| format!("serialize failed: {e}"))?
    );
    Ok(())
}
