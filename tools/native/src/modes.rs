// SPDX-License-Identifier: LGPL-2.1-or-later
//
// modes-replay: the replay loop of tools/modes-metrics.py, native (issue #408).
// Python still owns corpus reading, key-table probing, report assembly and
// summary; this binary plans and replays sentences and emits per-token records
// in the same shape the Python replay returned.

use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::collections::{BTreeSet, HashMap};
use std::ffi::{c_char, c_int, c_void, CStr, CString};
use std::io::{BufRead, BufWriter, Write};

const HANGUL: &str = "hangul";
const LATIN: &str = "latin";
const OTHER: &str = "other";

const CHOSEONG: [&str; 19] = [
    "ㄱ", "ㄲ", "ㄴ", "ㄷ", "ㄸ", "ㄹ", "ㅁ", "ㅂ", "ㅃ", "ㅅ", "ㅆ", "ㅇ", "ㅈ", "ㅉ", "ㅊ", "ㅋ",
    "ㅌ", "ㅍ", "ㅎ",
];
const JUNGSEONG: [&str; 21] = [
    "ㅏ", "ㅐ", "ㅑ", "ㅒ", "ㅓ", "ㅔ", "ㅕ", "ㅖ", "ㅗ", "ㅘ", "ㅙ", "ㅚ", "ㅛ", "ㅜ", "ㅝ", "ㅞ",
    "ㅟ", "ㅠ", "ㅡ", "ㅢ", "ㅣ",
];
const JONGSEONG: [&str; 28] = [
    "", "ㄱ", "ㄲ", "ㄳ", "ㄴ", "ㄵ", "ㄶ", "ㄷ", "ㄹ", "ㄺ", "ㄻ", "ㄼ", "ㄽ", "ㄾ", "ㄿ", "ㅀ",
    "ㅁ", "ㅂ", "ㅄ", "ㅅ", "ㅆ", "ㅇ", "ㅈ", "ㅊ", "ㅋ", "ㅌ", "ㅍ", "ㅎ",
];

#[derive(Deserialize)]
struct KeyTableFile {
    table: Table,
    #[serde(default)]
    literals: HashMap<String, String>,
}

#[derive(Deserialize)]
struct Table {
    cho: HashMap<String, String>,
    jung: HashMap<String, String>,
    jong: HashMap<String, String>,
}

#[repr(C)]
struct KeyResult {
    consumed: c_int,
    commit: *const c_char,
    preedit: *const c_char,
}

type CtxNew = unsafe extern "C" fn(*const *const c_char, c_int) -> *mut c_void;
type CtxFree = unsafe extern "C" fn(*mut c_void);
type LayerNew = unsafe extern "C" fn(
    *mut c_void,
    *const c_char,
    *const c_char,
    c_int,
) -> *mut c_void;
type LayerFree = unsafe extern "C" fn(*mut c_void);
type ProcessKey = unsafe extern "C" fn(
    *mut c_void,
    u32,
    u32,
    *mut KeyResult,
) -> c_int;
type TakeJudgement = unsafe extern "C" fn(*mut c_void) -> c_int;
type ToggleLanguage =
    unsafe extern "C" fn(*mut c_void, *mut KeyResult) -> c_int;
type Language = unsafe extern "C" fn(*const c_void) -> c_int;
type Reset = unsafe extern "C" fn(*mut c_void);
type LoadEnglish = unsafe extern "C" fn(*mut c_void) -> c_int;
type SetOption =
    unsafe extern "C" fn(*mut c_void, *const c_char, c_int) -> u8;
type Precompose =
    unsafe extern "C" fn(*const c_char, *mut c_char, usize) -> c_int;

struct Engine {
    _lib: libloading::Library,
    ctx: *mut c_void,
    ctx_new: CtxNew,
    ctx_free: CtxFree,
    layer_new: LayerNew,
    layer_free: LayerFree,
    process_key: ProcessKey,
    take_judgement: TakeJudgement,
    toggle_language: ToggleLanguage,
    language: Language,
    reset: Reset,
    load_english: LoadEnglish,
    set_option: SetOption,
    precompose: Precompose,
}

unsafe fn load_sym<T: Copy>(
    lib: &libloading::Library,
    name: &[u8],
) -> Result<T, String> {
    let s = lib
        .get::<T>(name)
        .map_err(|e| format!("missing symbol {}: {e}", String::from_utf8_lossy(name)))?;
    Ok(*s)
}

impl Engine {
    fn new(lib_path: &str, data_dir: &str) -> Result<Self, String> {
        let lib = unsafe {
            libloading::Library::new(lib_path)
                .map_err(|e| format!("cannot load {lib_path}: {e}"))?
        };
        let engine = unsafe {
            Self {
                ctx_new: load_sym(&lib, b"hunmin_ctx_new\0")?,
                ctx_free: load_sym(&lib, b"hunmin_ctx_free\0")?,
                layer_new: load_sym(&lib, b"hunmin_buffered_preedit_new\0")?,
                layer_free: load_sym(&lib, b"hunmin_buffered_preedit_free\0")?,
                process_key: load_sym(&lib, b"hunmin_buffered_preedit_process_key\0")?,
                take_judgement: load_sym(
                    &lib,
                    b"hunmin_buffered_preedit_take_judgement\0",
                )?,
                toggle_language: load_sym(
                    &lib,
                    b"hunmin_buffered_preedit_toggle_language\0",
                )?,
                language: load_sym(&lib, b"hunmin_buffered_preedit_language\0")?,
                reset: load_sym(&lib, b"hunmin_buffered_preedit_reset\0")?,
                load_english: load_sym(
                    &lib,
                    b"hunmin_buffered_preedit_load_english_shipped\0",
                )?,
                set_option: load_sym(&lib, b"hunmin_buffered_preedit_set_option\0")?,
                precompose: load_sym(&lib, b"hunmin_text_precompose\0")?,
                _lib: lib,
                ctx: std::ptr::null_mut(),
            }
        };
        let mut engine = engine;
        let cdata = CString::new(data_dir).map_err(|_| "data dir contains NUL")?;
        let dirs: [*const c_char; 1] = [cdata.as_ptr()];
        let ctx = unsafe { (engine.ctx_new)(dirs.as_ptr(), 1) };
        if ctx.is_null() {
            return Err(format!("no layouts loaded from {data_dir}"));
        }
        engine.ctx = ctx;
        Ok(engine)
    }

    fn layer(
        &self,
        hangul: &str,
        latin: &str,
        autoswitch: i32,
    ) -> Result<Layer<'_>, String> {
        let ch = CString::new(hangul).map_err(|_| "layout contains NUL")?;
        let cl = CString::new(latin).map_err(|_| "latin contains NUL")?;
        let h = unsafe { (self.layer_new)(self.ctx, ch.as_ptr(), cl.as_ptr(), 0) };
        if h.is_null() {
            return Err(format!("cannot build a layer for {hangul}/{latin}"));
        }
        let layer = Layer {
            engine: self,
            h,
            _hangul: ch,
            _latin: cl,
        };
        if unsafe { (self.load_english)(layer.h) } != 1 {
            return Err("the shipped English list did not load".into());
        }
        if !layer.set_option("autoswitch", autoswitch) {
            return Err(format!("'autoswitch' refused the value {autoswitch}"));
        }
        Ok(layer)
    }
}

impl Drop for Engine {
    fn drop(&mut self) {
        if !self.ctx.is_null() {
            unsafe { (self.ctx_free)(self.ctx) };
        }
    }
}

struct Layer<'a> {
    engine: &'a Engine,
    h: *mut c_void,
    _hangul: CString,
    _latin: CString,
}

impl Drop for Layer<'_> {
    fn drop(&mut self) {
        if !self.h.is_null() {
            unsafe { (self.engine.layer_free)(self.h) };
        }
    }
}

fn decode(p: *const c_char) -> String {
    if p.is_null() {
        return String::new();
    }
    unsafe { CStr::from_ptr(p) }.to_string_lossy().into_owned()
}

impl Layer<'_> {
    /* The engine emits conjoining jamo (issue #239); the frontend-facing
     * replay converts to modern precomposed syllables, as every adapter does. */
    fn decode_ui(&self, p: *const c_char) -> String {
        if p.is_null() {
            return String::new();
        }
        let raw = decode(p);
        if raw.is_empty() {
            return raw;
        }
        let mut out = vec![0u8; raw.len() + 1];
        let n = unsafe {
            (self.engine.precompose)(
                p,
                out.as_mut_ptr() as *mut c_char,
                out.len(),
            )
        };
        if n < 0 {
            return raw;
        }
        String::from_utf8_lossy(&out[..n as usize]).into_owned()
    }

    fn key(&self, base: u32, shift: u32) -> (i32, String, String) {
        let mut out = KeyResult {
            consumed: 0,
            commit: std::ptr::null(),
            preedit: std::ptr::null(),
        };
        let consumed =
            unsafe { (self.engine.process_key)(self.h, base, shift, &mut out) };
        (consumed, self.decode_ui(out.commit), self.decode_ui(out.preedit))
    }

    fn judgement(&self) -> i32 {
        unsafe { (self.engine.take_judgement)(self.h) }
    }

    fn toggle(&self) -> String {
        let mut out = KeyResult {
            consumed: 0,
            commit: std::ptr::null(),
            preedit: std::ptr::null(),
        };
        unsafe { (self.engine.toggle_language)(self.h, &mut out) };
        self.decode_ui(out.commit)
    }

    fn reset(&self) {
        unsafe { (self.engine.reset)(self.h) };
    }

    fn set_option(&self, name: &str, value: i32) -> bool {
        let cname = CString::new(name).expect("option name has no NUL");
        unsafe { (self.engine.set_option)(self.h, cname.as_ptr(), value) != 0 }
    }

    fn language(&self) -> String {
        lang_name(unsafe { (self.engine.language)(self.h) })
    }
}

fn lang_name(mode: i32) -> String {
    match mode {
        0 => HANGUL.to_string(),
        1 => LATIN.to_string(),
        _ => "?".to_string(),
    }
}

#[derive(Serialize)]
struct TokenRec {
    token: String,
    script: String,
    got: String,
    correct: bool,
    judged: Vec<String>,
    presses: i64,
    mode_after: String,
    keys: u64,
    flips: u64,
    display_keys: u64,
    missing: Vec<String>,
    backspaces: u64,
    repair: u64,
}

#[derive(Serialize)]
struct ArmResult {
    tokens: Vec<TokenRec>,
    delivered: String,
    commit_only: String,
    judged_all: Vec<String>,
    mode_after: String,
}

#[derive(Serialize)]
struct SentenceOut {
    id: String,
    keys: String,
    off: ArmResult,
    #[serde(skip_serializing_if = "Option::is_none")]
    raw: Option<ArmResult>,
    #[serde(skip_serializing_if = "Option::is_none")]
    on: Option<ArmResult>,
    #[serde(skip_serializing_if = "Vec::is_empty")]
    missing_all: Vec<String>,
}

struct TokenPlan {
    token: String,
    script: String,
    events: Vec<(u32, u32)>,
    missing: Vec<String>,
}

fn sg_event(ch: char) -> (u32, u32) {
    if ch.is_ascii_alphabetic() && ch.is_ascii_uppercase() {
        (ch.to_ascii_lowercase() as u32, 1)
    } else {
        (ch as u32, 0)
    }
}

fn script_of(token: &str) -> &'static str {
    let has_h = token
        .chars()
        .any(|c| ('\u{AC00}'..='\u{D7A3}').contains(&c));
    let has_l = token.chars().any(|c| c.is_ascii_alphabetic());
    if has_h && !has_l {
        HANGUL
    } else if has_l && !has_h {
        LATIN
    } else {
        OTHER
    }
}

fn display_language(text: &str) -> Option<&'static str> {
    let has_h = text.chars().any(|c| {
        let cp = c as u32;
        (0xAC00..=0xD7A3).contains(&cp)
            || (0x1100..=0x11FF).contains(&cp)
            || (0x3130..=0x318F).contains(&cp)
            || (0xA960..=0xA97F).contains(&cp)
            || (0xD7B0..=0xD7FF).contains(&cp)
    });
    let has_l = text.chars().any(|c| c.is_ascii_alphabetic());
    if has_h && !has_l {
        Some(HANGUL)
    } else if has_l && !has_h {
        Some(LATIN)
    } else {
        None
    }
}

fn hangul_events(
    text: &str,
    table: &Table,
    literals: &HashMap<String, String>,
) -> (Vec<(u32, u32)>, Vec<String>) {
    let mut events = Vec::new();
    let mut missing = Vec::new();
    for syl in text.chars() {
        let cp = syl as u32;
        if cp == 0x20 {
            events.push((0x20, 0));
            continue;
        }
        if !(0xAC00..=0xD7A3).contains(&cp) {
            let mut key = String::new();
            key.push(syl);
            match literals.get(&key) {
                Some(keys) => {
                    for c in keys.chars() {
                        events.push(sg_event(c));
                    }
                }
                None => missing.push(key),
            }
            continue;
        }
        let x = (cp - 0xAC00) as usize;
        let parts = [
            (CHOSEONG[x / 588], &table.cho),
            (JUNGSEONG[(x % 588) / 28], &table.jung),
            (JONGSEONG[x % 28], &table.jong),
        ];
        for (jamo, map) in parts {
            if jamo.is_empty() {
                continue;
            }
            match map.get(jamo) {
                Some(keys) => {
                    for c in keys.chars() {
                        events.push(sg_event(c));
                    }
                }
                None => missing.push(jamo.to_string()),
            }
        }
    }
    (events, missing)
}

fn plan_sentence(
    text: &str,
    table: &Table,
    literals: &HashMap<String, String>,
) -> Vec<TokenPlan> {
    let mut plan = Vec::new();
    for token in text.split(' ') {
        let script = script_of(token).to_string();
        let (events, missing) = if script == HANGUL {
            hangul_events(token, table, literals)
        } else {
            (token.chars().map(sg_event).collect(), Vec::new())
        };
        plan.push(TokenPlan {
            token: token.to_string(),
            script,
            events,
            missing,
        });
    }
    plan
}

fn sim_keys(plan: &[TokenPlan]) -> String {
    let mut out = String::new();
    for item in plan {
        for &(base, shift) in item.events.iter().chain(std::iter::once(&(0x20u32, 0u32))) {
            if shift != 0 {
                out.push_str("\\s");
            }
            let ch = char::from_u32(base).unwrap_or('\u{FFFD}');
            if shift == 0 && ch == '\\' {
                out.push_str("\\\\");
            } else {
                out.push(ch);
            }
        }
    }
    out
}

fn replay(
    layer: &Layer<'_>,
    plan: &[TokenPlan],
    autoswitch: i32,
    repairs: bool,
    judge_hold: i32,
) -> Result<ArmResult, String> {
    layer.reset();
    if !layer.set_option("autoswitch", autoswitch) {
        return Err(format!("the layer refused autoswitch={autoswitch}"));
    }
    if layer.language() != HANGUL {
        let spilled = layer.toggle();
        if !spilled.is_empty() {
            return Err(format!(
                "reset delivered {spilled:?} while returning to Hangul mode"
            ));
        }
    }
    if judge_hold != 0 && !layer.set_option("judge_hold", judge_hold) {
        return Err(format!("the layer refused judge_hold={judge_hold}"));
    }
    let mut out = Vec::new();
    let mut delivered = String::new();
    let mut commit_only = String::new();
    let mut judged_all = Vec::new();
    let mut prev_script = HANGUL.to_string();
    for item in plan {
        let mut presses: i64 = 0;
        if autoswitch == 0 && item.script != OTHER && item.script != prev_script {
            let pre = layer.toggle();
            presses += 1;
            if !pre.is_empty() {
                return Err(format!(
                    "toggle before '{}' delivered {pre:?} — text escaped at a mode boundary, \
                     which is not a case this model can price",
                    item.token
                ));
            }
        }
        let mut commits: Vec<String> = Vec::new();
        let mut forwarded = String::new();
        let mut judged: Vec<String> = Vec::new();
        let mut shown: Option<&'static str> = None;
        let mut flips: u64 = 0;
        let mut display_keys: u64 = 0;
        let mut seq = item.events.clone();
        seq.push((0x20, 0));
        for (base, shift) in seq {
            let (consumed, commit, preedit) = layer.key(base, shift);
            if !commit.is_empty() {
                commits.push(commit);
            }
            if consumed == 0 {
                forwarded.push(char::from_u32(base).unwrap_or('\u{FFFD}'));
            }
            if let Some(rendered) = display_language(&preedit) {
                display_keys += 1;
                match shown {
                    None => shown = Some(rendered),
                    Some(prev) if prev != rendered => {
                        flips += 1;
                        shown = Some(rendered);
                    }
                    _ => {}
                }
            }
            let j = layer.judgement();
            if j >= 0 {
                let name = lang_name(j);
                judged.push(name.clone());
                judged_all.push(name);
                let sw = layer.toggle();
                if !sw.is_empty() {
                    commits.push(sw);
                }
            }
        }
        let got = commits.concat();
        let chunk = format!("{got}{forwarded}");
        let commit_only_got = got.clone();
        let mode = layer.language();
        let correct = chunk == format!("{} ", item.token);
        let mut rec = TokenRec {
            token: item.token.clone(),
            script: item.script.clone(),
            got: chunk,
            correct,
            judged,
            presses,
            mode_after: mode.clone(),
            keys: item.events.len() as u64 + 1,
            flips,
            display_keys,
            missing: item.missing.clone(),
            backspaces: 0,
            repair: 0,
        };
        if repairs && !rec.correct {
            let got_str = &rec.got;
            let body = if let Some(stripped) = got_str.strip_suffix(' ') {
                stripped
            } else {
                got_str
            };
            let spilled = body.chars().count() as u64
                + forwarded.chars().filter(|&c| c != ' ').count() as u64;
            let mut press: i64 = 0;
            if item.script != OTHER && mode != item.script {
                layer.toggle();
                press = 1;
            }
            rec.backspaces = spilled;
            rec.repair = spilled + press as u64 + item.events.len() as u64;
            rec.presses += press;
        }
        if item.script != OTHER {
            prev_script = item.script.clone();
        }
        delivered.push_str(&rec.got);
        commit_only.push_str(&commit_only_got);
        out.push(rec);
    }
    let mode_after = layer.language();
    Ok(ArmResult {
        tokens: out,
        delivered,
        commit_only,
        judged_all,
        mode_after,
    })
}

pub fn run(args: &[String]) -> Result<(), String> {
    let mut lib = None;
    let mut data = None;
    let mut layout = None;
    let mut latin = None;
    let mut judge_hold: i32 = 0;
    let mut keytable_path = None;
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
            "--lib" => lib = Some(next(&mut i)?),
            "--data" => data = Some(next(&mut i)?),
            "--layout" => layout = Some(next(&mut i)?),
            "--latin" => latin = Some(next(&mut i)?),
            "--keytable" => keytable_path = Some(next(&mut i)?),
            "--judge-hold" => {
                judge_hold = next(&mut i)?
                    .parse()
                    .map_err(|_| "--judge-hold wants an integer".to_string())?
            }
            other => return Err(format!("unknown argument {other}")),
        }
        i += 1;
    }
    let lib = lib.ok_or("--lib is required")?;
    let data = data.ok_or("--data is required")?;
    let layout = layout.ok_or("--layout is required")?;
    let latin = latin.ok_or("--latin is required")?;
    let keytable_path = keytable_path.ok_or("--keytable is required")?;
    let key_text = std::fs::read_to_string(&keytable_path)
        .map_err(|e| format!("cannot read {keytable_path}: {e}"))?;
    let kt: KeyTableFile = serde_json::from_str(&key_text)
        .map_err(|e| format!("cannot parse {keytable_path}: {e}"))?;

    let engine = Engine::new(&lib, &data)?;
    let shared = engine.layer(&layout, &latin, 1)?;
    let stdin = std::io::stdin();
    let stdout = std::io::stdout();
    let mut out = BufWriter::new(stdout.lock());
    for line in stdin.lock().lines() {
        let line = line.map_err(|e| format!("stdin read failed: {e}"))?;
        if line.trim().is_empty() {
            continue;
        }
        let req: Value = serde_json::from_str(&line)
            .map_err(|e| format!("bad request line: {e}"))?;
        let id = req
            .get("id")
            .and_then(Value::as_str)
            .unwrap_or("")
            .to_string();
        let text = req
            .get("text")
            .and_then(Value::as_str)
            .ok_or("request line has no text")?
            .to_string();
        let plan = plan_sentence(&text, &kt.table, &kt.literals);
        let keys = sim_keys(&plan);
        let off = replay(&shared, &plan, 0, false, judge_hold)?;
        let not_inputtable = off.delivered != format!("{text} ");
        let mut missing_all: Vec<String> = Vec::new();
        let mut raw = None;
        let mut on = None;
        if !not_inputtable {
            raw = Some(replay(&shared, &plan, 1, false, judge_hold)?);
            on = Some(replay(&shared, &plan, 1, true, judge_hold)?);
        } else {
            let mut set = BTreeSet::new();
            for tok in &plan {
                for m in &tok.missing {
                    set.insert(m.clone());
                }
            }
            missing_all = set.into_iter().collect();
        }
        let result = SentenceOut {
            id,
            keys,
            off,
            raw,
            on,
            missing_all,
        };
        serde_json::to_writer(&mut out, &result)
            .map_err(|e| format!("stdout write failed: {e}"))?;
        out.write_all(b"\n")
            .map_err(|e| format!("stdout write failed: {e}"))?;
    }
    out.flush()
        .map_err(|e| format!("stdout flush failed: {e}"))?;
    Ok(())
}
