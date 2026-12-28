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
Type "printf 'Linux x86-64 | generated machine code | W^X memory\\n\\n'"
Enter
Sleep 700ms
Type "bash run_showcase.sh"
Enter
Sleep 75s
