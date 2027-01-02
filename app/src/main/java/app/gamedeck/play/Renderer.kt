package app.gamedeck.play

import java.io.File

/**
 * What tells a game to draw with Direct3D 11 where it would take 12, which not every phone can do.
 * Only the engines that are known to hear it are told, and never over what the player or the game says.
 */
object Renderer {
    private val SAID = Regex("""(^|\s)-(force-\S+|dx\d+|d3d\d+|sm\d|vulkan|opengl\S*)(?=\s|$)""", RegexOption.IGNORE_CASE)

    fun older(program: File, given: String): String {
        if (SAID.containsMatchIn(given)) return given
        val folder = program.parentFile ?: return given
        val argument = when {
            Unity.find(folder, program.nameWithoutExtension + "_Data") != null -> "-force-d3d11"
            // Unreal's own program, or the small one beside the engine's folder that starts it.
            program.nameWithoutExtension.endsWith("-Shipping", ignoreCase = true) || Unity.find(folder, "Engine")?.isDirectory == true -> "-dx11"
            else -> return given
        }
        return "$given $argument".trim()
    }
}
