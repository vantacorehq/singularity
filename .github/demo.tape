Output artifacts/singularity-native-demo.mp4

Set Shell "bash"
Set FontFamily "DejaVu Sans Mono"
Set FontSize 14
Set Width 1280
Set Height 800
Set Padding 24
Set Framerate 30
Set TypingSpeed 35ms
Set Theme "Catppuccin Mocha"

Hide
Type "clear"
Enter
Sleep 500ms
Show
Type "printf '\\033[1;35mSINGULARITY // NATIVE JIT SHOWCASE\\033[0m\\n'"
Enter
Sleep 700ms
Type "printf 'Compiler pipeline | x86-64 machine code | W^X execution\\n'"
Enter
Sleep 700ms
Type "printf 'Differential verification | disassembly | checksum benchmark\\n\\n'"
Enter
Sleep 900ms
Type "bash run_showcase.sh"
Enter
Sleep 75s
