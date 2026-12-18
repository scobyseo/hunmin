// SPDX-License-Identifier: LGPL-2.1-or-later
//
// Native helpers for the Python evaluation tools (issue #408):
//   hunmin-tools modes-replay   replay planned modes-metrics sentences through libhunmin
//   hunmin-tools hanja-prefix   measure partial-match Hanja prefix rounds over a corpus

#![recursion_limit = "512"]

mod hanja;
mod modes;

use std::process::ExitCode;

fn usage() -> ! {
    eprintln!("usage: hunmin-tools modes-replay ... | hanja-prefix ...");
    std::process::exit(2);
}

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().collect();
    if args.len() < 2 {
        usage();
    }
    let result = match args[1].as_str() {
        "modes-replay" => modes::run(&args[2..]),
        "hanja-prefix" => hanja::run(&args[2..]),
        _ => usage(),
    };
    match result {
        Ok(()) => ExitCode::SUCCESS,
        Err(msg) => {
            eprintln!("hunmin-tools: {msg}");
            ExitCode::from(2)
        }
    }
}
