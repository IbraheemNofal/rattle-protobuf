// Benchmark driver for pbwire. It is a `.rs` file, so it is in Rattle's Rust dialect: it has no
// contracts, overflow and bad indices abort, and Rattle still proves it memory safe. The parsing
// itself is pbwire's `walk`, which is proved total (no panic, no out-of-bounds, no overflow).
//
// Implements the decoder CLI contract of pbwire-bench/SPEC.md section 5:
//
//   bench ITER < corpus.bin
//
// Input: frames of a u32 little-endian length followed by that many bytes of one message.
// ITER = 0: verify mode, one line per message:
//   fields=<dec> xor=<16 hex> bytes=<dec>    or    error
// ITER >= 1: walk every message ITER times, then print one aggregate line from the last pass:
//   msgs=<n> ok=<n> err=<n> fields=<sum> xor=<xor> bytes=<sum>
// Sums are mod 2^64 over accepted messages. Broken framing: `bad framing` on stderr, exit 2.

use std::io::Read;

fn parse_runs(arg: &[u8]) -> Option<u64> {
    if arg.len() == 0 || arg.len() > 18 {
        return None;
    }
    let mut n: u64 = 0;
    for &c in arg {
        if c < b'0' || c > b'9' {
            return None;
        }
        n = n * 10 + (c - b'0') as u64;
    }
    Some(n)
}

fn main() {
    let mut args = std::env::args();
    let _program = args.next_bytes();
    let iters = match args.next_bytes() {
        None => {
            eprintln!("usage: bench ITER < corpus.bin");
            std::process::exit(2);
        }
        Some(arg) => match parse_runs(arg) {
            Some(n) => n,
            None => {
                eprintln!("usage: bench ITER < corpus.bin");
                std::process::exit(2);
            }
        },
    };

    let mut data = Vec::new();
    match std::io::stdin().read_to_end(&mut data) {
        Ok(_) => {}
        Err(_) => {
            eprintln!("cannot read stdin");
            std::process::exit(2);
        }
    }

    // Split the input into frames once, outside the timed passes.
    let mut starts: Vec<usize> = Vec::new();
    let mut ends: Vec<usize> = Vec::new();
    let mut at = 0;
    while at < data.len() {
        if data.len() - at < 4 {
            eprintln!("bad framing");
            std::process::exit(2);
        }
        let len = (data[at] as usize)
            | (data[at + 1] as usize) << 8
            | (data[at + 2] as usize) << 16
            | (data[at + 3] as usize) << 24;
        at += 4;
        if data.len() - at < len {
            eprintln!("bad framing");
            std::process::exit(2);
        }
        starts.push(at);
        ends.push(at + len);
        at += len;
    }

    if iters == 0 {
        let mut m = 0;
        while m < starts.len() {
            match pbwire::walk(&data[starts[m]..ends[m]]) {
                Ok(s) => println!("fields={} xor={:016x} bytes={}", s.fields, s.xor, s.bytes),
                Err(_) => println!("error"),
            }
            m += 1;
        }
        return;
    }

    let mut ok: u64 = 0;
    let mut err: u64 = 0;
    let mut fields: u64 = 0;
    let mut xor: u64 = 0;
    let mut bytes: u64 = 0;
    let mut run = 0;
    while run < iters {
        ok = 0;
        err = 0;
        fields = 0;
        xor = 0;
        bytes = 0;
        let mut m = 0;
        while m < starts.len() {
            match pbwire::walk(&data[starts[m]..ends[m]]) {
                Ok(s) => {
                    ok += 1;
                    fields = fields.wrapping_add(s.fields);
                    bytes = bytes.wrapping_add(s.bytes);
                    xor ^= s.xor;
                }
                Err(_) => err += 1,
            }
            m += 1;
        }
        run += 1;
    }

    println!(
        "msgs={} ok={} err={} fields={} xor={:016x} bytes={}",
        starts.len(), ok, err, fields, xor, bytes
    );
}
