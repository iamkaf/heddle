use std::{env, path::PathBuf, process::Command};

fn run(command: &mut Command) {
    let status = command
        .status()
        .unwrap_or_else(|e| panic!("{command:?}: {e}"));
    assert!(status.success(), "{command:?} failed");
}

fn main() {
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let root = env::current_dir().unwrap();
    let msvc = env::var("CARGO_CFG_TARGET_ENV").unwrap() == "msvc";
    let liblzma = env::var_os("CARGO_FEATURE_LIBLZMA").is_some();
    let mut sources = vec!["lzma.c", "../unpack.c", "../unsplit.c"];
    if !liblzma {
        sources.extend(["../lzma/LzmaEnc.c", "../lzma/LzFind.c"]);
        println!("cargo:rerun-if-changed=../lzma");
    }
    println!("cargo:rerun-if-changed=../heddle.h");
    println!("cargo:rerun-if-env-changed=CC");
    println!("cargo:rerun-if-env-changed=AR");

    // Compile in OUT_DIR so the native tools never leave objects in the tree.
    let mut cc =
        Command::new(env::var_os("CC").unwrap_or_else(|| if msvc { "cl" } else { "cc" }.into()));
    let mut ar =
        Command::new(env::var_os("AR").unwrap_or_else(|| if msvc { "lib" } else { "ar" }.into()));
    cc.current_dir(&out);
    ar.current_dir(&out);
    if msvc {
        cc.args([
            "/nologo",
            "/O2",
            "/std:c11",
            "/c",
            "/DHEDDLE_CHECKED",
            "/DHEDDLE_STATE",
            "/D_7ZIP_ST",
        ]);
        ar.args(["/nologo", "/OUT:heddle_native.lib"]);
    } else {
        cc.args([
            "-O2",
            "-std=c11",
            "-fPIC",
            "-c",
            "-DHEDDLE_CHECKED",
            "-DHEDDLE_STATE",
            "-D_7ZIP_ST",
        ]);
        ar.args(["crs", "libheddle_native.a"]);
    }
    if liblzma {
        cc.arg("-DHEDDLE_LIBLZMA");
    }
    for source in sources {
        println!("cargo:rerun-if-changed={source}");
        let path = root.join(source);
        cc.arg(&path);
        ar.arg(
            path.with_extension(if msvc { "obj" } else { "o" })
                .file_name()
                .unwrap(),
        );
    }
    run(&mut cc);
    run(&mut ar);
    println!("cargo:rustc-link-search=native={}", out.display());
    println!("cargo:rustc-link-lib=static=heddle_native");
    if liblzma {
        println!("cargo:rustc-link-lib=lzma");
    }
}
