; A game's installer as NSIS makes one, for the device test.
Name "Nsis Game"
OutFile "${OUT}/nsis-setup.exe"
InstallDir "$PROGRAMFILES64\Nsis Game"
SetCompressor /SOLID lzma
RequestExecutionLevel user

Section
  SetOutPath "$INSTDIR"
  File /oname=window.exe "${OUT}/nsis-program.exe"
  WriteRegStr HKCU "Software\Nsis Game" "Path" "$INSTDIR"
  WriteUninstaller "$INSTDIR\uninstall.exe"
SectionEnd

; As a real installer has one; what it takes away does not matter here.
Section "Uninstall"
  Delete "$INSTDIR\window.exe"
SectionEnd
