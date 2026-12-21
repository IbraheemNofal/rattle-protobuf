//! bench_prost - Rust prost benchmarks (CLI contract: SPEC.md section 5).
//!
//!   bench_prost ITER [MODE] [TYPE] < corpus.bin
//!
//! MODE:
//!   full    `Record::decode(&[u8])` - idiomatic prost, fresh message per decode
//!   merge   `msg.clear(); msg.merge(&[u8])` into one reused message
//!   walk    schema-less top-level walk using prost's public
//!           `prost::encoding::decode_varint` (prost semantics, SPEC.md checks on top)
//! TYPE: Record (default) or VarintHeavy
use prost::Message;
use std::io::Read;
use std::time::Instant;

pub mod pbbench {
    include!(concat!(env!("OUT_DIR"), "/pbbench.rs"));
}

fn load() -> (Vec<u8>, Vec<(usize, usize)>) {
    let mut buf = Vec::new();
    std::io::stdin().read_to_end(&mut buf).expect("read stdin");
    let mut msgs = Vec::new();
    let mut pos = 0usize;
    while pos < buf.len() {
        if buf.len() - pos < 4 {
            eprintln!("corpus framing error: partial length prefix at {pos}");
            std::process::exit(2);
        }
        let n = u32::from_le_bytes(buf[pos..pos + 4].try_into().unwrap()) as usize;
        pos += 4;
        if n > buf.len() - pos {
            eprintln!("corpus framing error: frame at {} overruns file", pos - 4);
            std::process::exit(2);
        }
        msgs.push((pos, n));
        pos += n;
    }
    (buf, msgs)
}

#[derive(Default, Clone, Copy)]
struct Walk {
    fields: u64,
    xor: u64,
    bytes: u64,
}

/// Top-level walk using prost's varint decoder. prost::encoding::decode_varint
/// already rejects >10-byte varints and a 10th byte > 1 (as of 0.14);
/// the remaining SPEC.md rules are explicit here.
#[inline]
fn walk(msg: &[u8]) -> Option<Walk> {
    use prost::encoding::decode_varint;
    let mut b: &[u8] = msg;
    let mut w = Walk::default();
    while !b.is_empty() {
        let tag = decode_varint(&mut b).ok()?;
        if tag > u32::MAX as u64 || (tag >> 3) == 0 {
            return None;
        }
        match tag & 7 {
            0 => w.xor ^= decode_varint(&mut b).ok()?,
            1 => {
                if b.len() < 8 {
                    return None;
                }
                w.xor ^= u64::from_le_bytes(b[..8].try_into().unwrap());
                b = &b[8..];
            }
            2 => {
                let len = decode_varint(&mut b).ok()?;
                if len > b.len() as u64 {
                    return None;
                }
                b = &b[len as usize..];
                w.bytes += len;
            }
            5 => {
                if b.len() < 4 {
                    return None;
                }
                w.xor ^= u32::from_le_bytes(b[..4].try_into().unwrap()) as u64;
                b = &b[4..];
            }
            _ => return None,
        }
        w.fields += 1;
    }
    Some(w)
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() < 2 {
        eprintln!("usage: {} ITER [full|merge|walk] [Record|VarintHeavy] < corpus.bin", args[0]);
        std::process::exit(64);
    }
    let iters: u64 = args[1].parse().expect("bad iteration count");
    let mode = args.get(2).map(String::as_str).unwrap_or("full");
    let varint = args.get(3).map(String::as_str) == Some("VarintHeavy");
    let (buf, msgs) = load();
    let get = |&(o, n): &(usize, usize)| &buf[o..o + n];

    if mode == "walk" {
        if iters == 0 {
            for m in &msgs {
                match walk(get(m)) {
                    Some(w) => println!("fields={} xor={:016x} bytes={}", w.fields, w.xor, w.bytes),
                    None => println!("error"),
                }
            }
            return;
        }
        let (mut ok, mut err, mut tot) = (0u64, 0u64, Walk::default());
        let t0 = Instant::now();
        for _ in 0..iters {
            ok = 0;
            err = 0;
            tot = Walk::default();
            for m in &msgs {
                match walk(std::hint::black_box(get(m))) {
                    Some(w) => {
                        ok += 1;
                        tot.fields += w.fields;
                        tot.xor ^= w.xor;
                        tot.bytes += w.bytes;
                    }
                    None => err += 1,
                }
            }
        }
        let ns = t0.elapsed().as_nanos();
        println!(
            "msgs={} ok={} err={} fields={} xor={:016x} bytes={}",
            msgs.len(), ok, err, tot.fields, tot.xor, tot.bytes
        );
        eprintln!("time_ns={ns}");
        return;
    }

    let decode_one = |data: &[u8], rec: &mut pbbench::Record, vh: &mut pbbench::VarintHeavy| -> bool {
        match (mode, varint) {
            ("full", false) => pbbench::Record::decode(data).map(|m| std::hint::black_box(m)).is_ok(),
            ("full", true) => pbbench::VarintHeavy::decode(data).map(|m| std::hint::black_box(m)).is_ok(),
            ("merge", false) => {
                rec.clear();
                rec.merge(data).is_ok()
            }
            ("merge", true) => {
                vh.clear();
                vh.merge(data).is_ok()
            }
            _ => {
                eprintln!("unknown mode {mode}");
                std::process::exit(64);
            }
        }
    };
    let mut rec = pbbench::Record::default();
    let mut vh = pbbench::VarintHeavy::default();
    if iters == 0 {
        for m in &msgs {
            println!("{}", if decode_one(get(m), &mut rec, &mut vh) { "ok" } else { "error" });
        }
        return;
    }
    let (mut ok, mut err) = (0u64, 0u64);
    let t0 = Instant::now();
    for _ in 0..iters {
        ok = 0;
        err = 0;
        for m in &msgs {
            if decode_one(std::hint::black_box(get(m)), &mut rec, &mut vh) {
                ok += 1;
            } else {
                err += 1;
            }
        }
    }
    let ns = t0.elapsed().as_nanos();
    std::hint::black_box(&rec);
    println!("msgs={} ok={} err={}", msgs.len(), ok, err);
    eprintln!("time_ns={ns}");
}
