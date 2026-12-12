fn main() {
    println!("cargo:rerun-if-changed=native");
    let mut cc = cc::Build::new();
    match std::env::var("CARGO_CFG_TARGET_OS").unwrap().as_str() {
        "macos" => {
            cc.file("native/drag_mac.m")
                .file("native/mouse_mac.m")
                .file("native/mac.m")
                .file("native/stream_mac.m")
                .file("native/stream_audio_mac.m")
                .flag("-fobjc-arc");
            // Rust links with -nodefaultlibs. AppKit availability checks in ObjC
            // use the compiler-rt platform-version helper on older macOS targets.
            let runtime = cc
                .get_compiler()
                .to_command()
                .arg("-print-file-name=libclang_rt.osx.a")
                .output()
                .expect("query Clang runtime");
            assert!(runtime.status.success());
            println!(
                "cargo:rustc-link-arg={}",
                String::from_utf8(runtime.stdout).unwrap().trim()
            );
            println!("cargo:rustc-link-lib=framework=AppKit");
            println!("cargo:rustc-link-lib=framework=ApplicationServices");
            println!("cargo:rustc-link-lib=framework=QuartzCore");
            for f in [
                "Carbon",
                "CoreImage",
                "CoreVideo",
                "CoreMedia",
                "ImageIO",
                "AudioToolbox",
                "CoreAudio",
            ] {
                println!("cargo:rustc-link-lib=framework={f}");
            }
            println!("cargo:rustc-link-arg=-Wl,-weak_framework,ScreenCaptureKit");
        }
        "windows" => {
            let mut shell = cc::Build::new();
            shell
                .cpp(true)
                .cpp_link_stdlib(None)
                .file("native/drag_win.cpp")
                .file("native/paint_win.cpp")
                .file("native/stream_win.cpp")
                .file("native/stream_audio_win.cpp");
            if shell.get_compiler().is_like_msvc() {
                shell.flag("/utf-8");
            } else {
                shell.flag("-fno-exceptions").flag("-fno-rtti");
            }
            shell.compile("seamless_shell");
            cc.file("native/windows.c").file("native/mouse_win.c");
            if cc.get_compiler().is_like_msvc() {
                cc.flag("/utf-8");
            }
            for lib in [
                "gdiplus",
                "user32",
                "gdi32",
                "shell32",
                "oleacc",
                "oleaut32",
                "ole32",
                "uuid",
                "comctl32",
                "winmm",
                "mmdevapi",
                "d3d11",
                "dwmapi",
                "runtimeobject",
            ] {
                println!("cargo:rustc-link-lib={lib}");
            }
        }
        _ => panic!("Seamless requires macOS or Windows"),
    }
    cc.compile("seamless_ui");
}
