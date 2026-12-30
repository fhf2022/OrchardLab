// SPDX-License-Identifier: GPL-3.0-or-later
// Windows equivalent of the SDK's two aarch64-unknown-linux-ohos-clang shell drivers.
// Invoked by Cargo as both the native dependency compiler and final linker.
use std::{env, path::PathBuf, process};

fn main() {
    // Cargo passes target rustflags only to cross-compiled crates. Its build
    // scripts and procedural macros also need the local GNU host runtime.
    if env::current_exe().unwrap().file_stem().unwrap() == "host-rustc" {
        let mut args = env::args_os().skip(1);
        let compiler = args.next().expect("rustc");
        let args = args.collect::<Vec<_>>();
        let mut command = process::Command::new(compiler);
        if !args.iter().any(|x| x == "--target" || x.to_string_lossy().starts_with("--target=")) {
            command.args(["-C", "link-self-contained=yes"]);
        }
        process::exit(command.args(args).status().expect("rustc failed").code().unwrap_or(1));
    }
    let sdk = PathBuf::from(env::var_os("OHOS_SDK_NATIVE").expect("OHOS_SDK_NATIVE"));
    let cxx = env::current_exe().unwrap().file_stem().unwrap().to_string_lossy().ends_with("++");
    let clang = if cxx { "clang++.exe" } else { "clang.exe" };
    let mut sysroot = std::ffi::OsString::from("--sysroot=");
    sysroot.push(sdk.join("sysroot"));
    let status = process::Command::new(sdk.join("llvm/bin").join(clang))
        .args(["-target", "aarch64-linux-ohos", "-D__MUSL__"])
        .arg(sysroot)
        .args(env::args_os().skip(1))
        .status().expect("Harmony clang");
    process::exit(status.code().unwrap_or(1));
}
