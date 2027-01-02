import app.gamedeck.play.Missing
import app.gamedeck.play.RedistRules
import app.gamedeck.stores.LauncherKind

/** What a game brings along to install. */
private fun redistributables() {
    val plan = RedistRules.plan(
        listOf(
            "_CommonRedist/vcredist/2005/vcredist_x86.exe",
            "_CommonRedist/vcredist/2010/vcredist_x64.exe",
            "_CommonRedist/vcredist/2022/VC_redist.x64.exe",
            "_CommonRedist/vcredist/2010/readme.txt",
            "_CommonRedist/OpenAL/2.0.7.0/oalinst.exe",
            "_CommonRedist/PhysX/9.13/PhysX-SystemSoftware.msi",
            "_CommonRedist/DirectX/Jun2010/DXSETUP.exe",
            "_CommonRedist/DotNet/4.0/dotNetFx40_Full_x86_x64.exe",
            "_CommonRedist/Other/setup.exe",
        ),
    )
    same(
        "installers and their words",
        plan.run.map { "${it.path.substringAfterLast('/')} ${it.arguments.joinToString(" ")}" },
        listOf(
            "oalinst.exe /silent",
            "PhysX-SystemSoftware.msi /qn /norestart",
            "vcredist_x86.exe /q",
            "vcredist_x64.exe /q /norestart",
            "VC_redist.x64.exe /install /quiet /norestart",
        ),
    )
    same("installers left out", plan.left.map { it.substringAfterLast('/') }, listOf("DXSETUP.exe", "dotNetFx40_Full_x86_x64.exe", "setup.exe"))
    same("what is fetched", listOf("vcredist", "DirectX", "DotNet", "PhysX").map { RedistRules.fetched("_commonredist/$it/a.exe") }, listOf(true, false, false, true))
    same("never run", RedistRules.due(emptyList(), "a 1"), true)
    same("cut off once", RedistRules.due(listOf("begun a 1"), "a 1"), true)
    same("cut off twice", RedistRules.due(listOf("begun a 1", "begun a 1"), "a 1"), false)
    same("done", RedistRules.due(listOf("begun a 1", "done a 1"), "a 1"), false)
    same("another one", RedistRules.due(listOf("done a 1"), "a 2"), true)
}

private fun missing() {
    val log = """
        0024:err:module:import_dll Library mfc140u.dll (which is needed by L"Z:\\games\\7\\Game.exe") not found
        0024:err:module:import_dll Library mfc140u.dll (which is needed by L"Z:\\games\\7\\Game.exe") not found
        wine: Call from 00007B00 to unimplemented function d3d11.dll.D3D11Fictive, aborting
        0030:err:ole:com_get_class_object class {0002E005-0000-0000-C000-000000000046} not registered
        0030:trace:loaddll:build_module Loaded L"C:\\windows\\system32\\ntdll.dll"
    """.trimIndent()
    same(
        "what was missing",
        Missing.of(log.lineSequence()),
        listOf(
            "  library: mfc140u.dll, needed by Game.exe",
            "  function: d3d11.dll.D3D11Fictive",
            "  COM class: {0002E005-0000-0000-C000-000000000046}",
        ),
    )
    same("nothing missing", Missing.of(sequenceOf("gamedeck: all is well")), emptyList<String>())
}

private fun launchers() {
    same("no launcher", LauncherKind.of(listOf("", "", "")), null)
    same("EA's", listOf("The EA App", "Origin").map { LauncherKind.of(listOf(it)) }, listOf(LauncherKind.EA, LauncherKind.EA))
    same("Ubisoft's", LauncherKind.of(listOf("", "", "ubisoft")), LauncherKind.UBISOFT)
    same("another", LauncherKind.of(listOf("Some Launcher")), LauncherKind.OTHER)
}

internal fun every() {
    redistributables()
    missing()
    launchers()
}
