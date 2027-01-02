package app.gamedeck

import android.app.Activity
import android.content.Intent
import android.os.Bundle
import app.gamedeck.local.LocalLibrary
import app.gamedeck.local.OwnGame
import app.gamedeck.local.OwnRules
import app.gamedeck.steam.SteamPage
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/** Test builds only: opens the app as if somebody were signed in, for CI to take pictures of it. */
class DemoActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // One of Steam's public pages as the app shows it; signed in nowhere.
        intent.getStringExtra("web")?.let { address ->
            Look.apply(this)
            setContentView(SteamWeb.create(this, { _, _ -> }, {}).apply { loadUrl(address) })
            return
        }
        val steamId = "76561197960287930"
        SignIn.adopt(Session("player_one", steamId, "none"))
        val now = System.currentTimeMillis() / 1000
        val games = JSONArray()
        if (!intent.getBooleanExtra("empty", false)) {
            for ((i, game) in GAMES.withIndex()) {
                games.put(
                    JSONObject().put("appid", game.first).put("name", game.second)
                        .put("playtime_forever", if (i % 5 == 4) 25 else 4000 / (i + 1))
                        .put("rtime_last_played", if (i < 12) now - i * 200_000L else 0),
                )
            }
        }
        // One game without library art, whose wide picture stands on a blurred copy of itself.
        val art = JSONObject().put(
            "550",
            JSONObject().put("v", 2).put("h", "https://cdn.cloudflare.steamstatic.com/steam/apps/550/header.jpg"),
        )
        File(filesDir, "library.json")
            .writeText(JSONObject().put("steamid", steamId).put("games", games).put("art", art).toString())
        val folder = File(filesDir, "games")
        for (id in listOf(620, 105600)) {
            File(folder, "$id/bin").mkdirs()
            File(folder, "$id/bin/Game.exe").writeText("")
            File(folder, "$id.done").writeText("")
        }
        // One that speaks to Steam, so that the rows about Steam are there to be pictured.
        File(folder, "620/bin/steam_api64.dll").writeText("")
        File(folder, "413150").mkdirs()
        // A game of the player's own, as the last one played, where its screens are to be looked at.
        File(filesDir, "library-local.json").delete()
        if (intent.getBooleanExtra("own", false)) {
            val id = OwnRules.FIRST
            LocalLibrary.put(this, OwnGame(id, "demo", "My own adventure", warned = true))
            File(folder, "$id").mkdirs()
            File(folder, "$id/Adventure.exe").writeText("")
            File(folder, "$id.done").writeText("")
            File(filesDir, "played").mkdirs()
            File(filesDir, "played/$id").writeText("600\n${now + 60}")
        }
        Downloads.publish(Download(413150, "Stardew Valley", 210_000_000, 640_000_000))
        SteamPage.stand = { DemoTalks() }
        startActivity(Intent(this, ShellActivity::class.java))
        finish()
    }

    private companion object {
        val GAMES = listOf(
            620 to "Portal 2", 413150 to "Stardew Valley", 105600 to "Terraria", 367520 to "Hollow Knight",
            400 to "Portal", 220 to "Half-Life 2", 70 to "Half-Life", 550 to "Left 4 Dead 2",
            504230 to "Celeste", 1145360 to "Hades", 264710 to "Subnautica", 391540 to "Undertale",
            250900 to "The Binding of Isaac: Rebirth", 646570 to "Slay the Spire", 588650 to "Dead Cells",
            8930 to "Sid Meier's Civilization V", 22380 to "Fallout: New Vegas", 1 to "A game that the store has no picture of",
        )
    }
}
