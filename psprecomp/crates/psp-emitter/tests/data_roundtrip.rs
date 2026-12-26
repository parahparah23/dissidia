//! The generated `data_sections.cpp`, compiled and run: psp_init_data_sections must leave exactly the segments' bytes in guest memory,
//! whatever was there before, and must not touch the bytes around them.
//!
//! PSPRECOMP_TEST_CXX="<compiler> [args]" uses another compiler than `c++` (e.g. "/path/to/zig c++").

use std::process::Command;

use base64::{engine::general_purpose::STANDARD as B64, Engine as _};
use psp_emitter::emit_data_sections;
use psp_parser::analysis_json::JsonSegment;

const MEM: usize = 0x0094_0000;   // guest memory of the test (offsets after the 0x07FFFFFF mask)

fn seg(vaddr: u32, data: &[u8]) -> JsonSegment {
    JsonSegment {
        p_vaddr: format!("0x{vaddr:08X}"),
        p_filesz: data.len() as u64,
        p_memsz: data.len() as u64,
        p_flags: 5,
        data_b64: B64.encode(data),
    }
}

/// Repeatable bytes (xorshift64).
fn noise(n: usize) -> Vec<u8> {
    let mut x = 0x9E37_79B9_7F4A_7C15u64;
    (0..n)
        .map(|_| {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            (x >> 32) as u8
        })
        .collect()
}

#[test]
fn compiled_data_sections_give_back_every_byte() {
    // what a compiler could read differently: trigraphs, quotes, backslashes, a NUL or another escape followed by digits, line ends,
    // string prefixes, comment and raw string openers
    let nasty = b"??=??/\n??'??(\"\\\"\\\\\\x41\\0\\n%:/*//R\"(x)\"L\"u8\"\0007\x001\x0077\0\0\x019\xFF9\xFFFF\r\n\t\x1A\x7F\xC3\xA9";
    let mut code = noise(64 * 1024);
    code.extend_from_slice(nasty);
    code.extend(0..=255u8);
    code.extend(nasty.iter().rev());
    let mut bss = vec![0u8; 5000];   // some data, then a zero rest
    bss[0] = 1;
    bss[251] = b'"';
    let mut full_line = vec![b'?'; 256];   // one literal of the full length, every byte escaped
    full_line[255] = b'\\';
    let segs = [
        (0x0880_4040u32, code),
        (0x0890_0000, bss),
        (0x0891_0000, vec![0u8; 777]),
        (0x0892_0001, full_line),
        (0x0893_0000, vec![]),
    ];

    let generated = emit_data_sections(&segs.iter().map(|(v, d)| seg(*v, d)).collect::<Vec<_>>()).unwrap();
    let src = format!(
        r#"{generated}
#include <cstdio>
#include <cstdlib>
int main(int, char** v) {{
    const size_t n = {MEM};
    uint8_t* m = static_cast<uint8_t*>(std::malloc(n));
    if (!m) return 2;
    std::memset(m, 0xA5, n);
    psp_init_data_sections(m);
    FILE* f = std::fopen(v[1], "wb");
    if (!f || std::fwrite(m, 1, n, f) != n || std::fclose(f)) return 3;
    return 0;
}}
"#
    );
    let mut want = vec![0xA5u8; MEM];
    for (v, d) in &segs {
        let o = (*v & 0x07FF_FFFF) as usize;
        want[o..o + d.len()].copy_from_slice(d);
    }

    let dir = std::env::temp_dir().join(format!("psprecomp_data_{}", std::process::id()));
    std::fs::create_dir_all(&dir).expect("mkdir");
    let (cpp, bin, image) = (dir.join("data.cpp"), dir.join("data"), dir.join("image.bin"));
    std::fs::write(&cpp, &src).expect("write");
    let cxx = std::env::var("PSPRECOMP_TEST_CXX").unwrap_or_else(|_| "c++".into());
    let cxx: Vec<&str> = cxx.split_whitespace().collect();
    for std in ["-std=gnu++17", "-std=c++14"] {   // c++14 still reads trigraphs
        let cc = Command::new(cxx[0])
            .args(&cxx[1..])
            .args([std, "-O1", "-Wall", "-Werror", "-o"])
            .arg(&bin)
            .arg(&cpp)
            .output()
            .expect("host c++ compiler");
        assert!(cc.status.success(), "{std}: the generated C++ must compile:\n{}", String::from_utf8_lossy(&cc.stderr));
        let run = Command::new(&bin).arg(&image).status().expect("run");
        assert!(run.success(), "{std}: {run}");
        let got = std::fs::read(&image).expect("image");
        assert_eq!(got.len(), want.len());
        if let Some(i) = (0..MEM).find(|&i| got[i] != want[i]) {
            panic!("{std}: byte 0x{i:08X}: got {:02X}, want {:02X}", got[i], want[i]);
        }
    }
    let _ = std::fs::remove_dir_all(&dir);
}
