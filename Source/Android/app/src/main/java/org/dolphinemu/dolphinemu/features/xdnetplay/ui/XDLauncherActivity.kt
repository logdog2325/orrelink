// SPDX-License-Identifier: GPL-2.0-or-later

package org.dolphinemu.dolphinemu.features.xdnetplay.ui

import android.content.Context
import android.content.Intent
import android.os.Bundle
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.splashscreen.SplashScreen.Companion.installSplashScreen
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.lifecycle.asFlow
import androidx.lifecycle.lifecycleScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.launchIn
import kotlinx.coroutines.flow.onEach
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.dolphinemu.dolphinemu.R
import org.dolphinemu.dolphinemu.features.netplay.NetplayManager
import org.dolphinemu.dolphinemu.features.netplay.ui.NetplayActivity
import org.dolphinemu.dolphinemu.features.netplay.ui.NetplaySetupActivity
import org.dolphinemu.dolphinemu.features.xdnetplay.BattleStyleBridge
import org.dolphinemu.dolphinemu.features.xdnetplay.FormatBridge
import org.dolphinemu.dolphinemu.features.xdnetplay.LobbySession
import org.dolphinemu.dolphinemu.features.xdnetplay.NetPlayIndexBridge
import org.dolphinemu.dolphinemu.features.xdnetplay.SaveImportBridge
import org.dolphinemu.dolphinemu.features.xdnetplay.XdMatchmaker
import java.io.File
import java.security.MessageDigest
import org.dolphinemu.dolphinemu.features.settings.model.BooleanSetting
import org.dolphinemu.dolphinemu.features.settings.model.IntSetting
import org.dolphinemu.dolphinemu.features.settings.model.NativeConfig
import org.dolphinemu.dolphinemu.features.settings.model.StringSetting
import org.dolphinemu.dolphinemu.features.xdnetplay.gen3.EmeraldSave
import org.dolphinemu.dolphinemu.features.xdnetplay.gen3.SaveImport
import org.dolphinemu.dolphinemu.features.xdnetplay.gen3.SaveNaming
import org.dolphinemu.dolphinemu.features.xdnetplay.input.AutoMapper
import org.dolphinemu.dolphinemu.features.settings.ui.MenuTag
import org.dolphinemu.dolphinemu.features.settings.ui.SettingsActivity
import org.dolphinemu.dolphinemu.model.GameFileCache
import org.dolphinemu.dolphinemu.activities.EmulationActivity
import org.dolphinemu.dolphinemu.services.GameFileCacheManager
import org.dolphinemu.dolphinemu.ui.main.MainActivity
import org.dolphinemu.dolphinemu.ui.main.ThemeProvider
import org.dolphinemu.dolphinemu.utils.AfterDirectoryInitializationRunner
import org.dolphinemu.dolphinemu.utils.ContentHandler
import org.dolphinemu.dolphinemu.utils.DirectoryInitialization
import org.dolphinemu.dolphinemu.utils.ThemeHelper

class XDLauncherActivity : AppCompatActivity(), ThemeProvider {
    override var themeId: Int = 0

    private var initialized by mutableStateOf(false)
    private var xdGameFound by mutableStateOf(false)
    private var emeraldRomSet by mutableStateOf(false)
    private var teamSavesReady by mutableStateOf(false)
    private var controllerMapped by mutableStateOf(false)
    private var biosLinkReady by mutableStateOf(false)
    private var statusMessage by mutableStateOf<String?>(null)
    private var watchRefusal by mutableStateOf<String?>(null)

    // Cosmetic battle-style selectors (host side). The option tables live in
    // native code (BattleCustomizer) and are fetched once directories are
    // ready; the four selections mirror the native MAIN_XD_STYLE_* config
    // keys, which is where the host's code assembly reads them at Start.
    private var modelOptions by mutableStateOf<List<BattleStyleBridge.StyleOption>>(emptyList())
    private var musicOptions by mutableStateOf<List<BattleStyleBridge.StyleOption>>(emptyList())
    private var venueOptions by mutableStateOf<List<BattleStyleBridge.StyleOption>>(emptyList())
    private var hostModelId by mutableStateOf(0)
    private var guestModelId by mutableStateOf(0)
    private var musicId by mutableStateOf(0)
    private var venueId by mutableStateOf(0)

    // The one-tap battle FORMAT pick (FormatBridge.selectableFormats), persisted
    // in the native Main/XDNetplay/Format key via the settings model, exactly
    // like the Battle Style picks above. The key's value is what the room
    // opens with when this device hosts; a pick here is already "applied".
    // Re-read from the key on resume; Orre Colosseum is the key's default.
    private var formatId by mutableStateOf(FormatBridge.FORMAT_ORRE_COLOSSEUM)
    // Host's battle timer (native Main/XDNetplay/Timer* keys). Applied by
    // shared core through the same rules pin as the format when this device
    // hosts with a rules format; a joiner's values do nothing.
    private var timerEnabled by mutableStateOf(false)
    private var timerTurnSeconds by mutableStateOf(60)
    private var timerGameMinutes by mutableStateOf(20)

    // The practice bot (native Main/XDNetplay/Practice* keys): its name, trainer model and team,
    // "" for a random sample team. Read by shared core when a practice battle boots.
    private var practiceName by mutableStateOf(PRACTICE_DEFAULT_NAME)
    private var practiceModelId by mutableStateOf(PRACTICE_DEFAULT_MODEL)
    private var practiceTeam by mutableStateOf("")

    // "Watch a battle" (native Main/XDNetplay/Watch* keys).
    private var watchSetup by mutableStateOf(WatchSetup())

    /** True from the moment "Search for Match" is tapped until it joins, hosts or gives up. */
    private var searching by mutableStateOf(false)

    // Save Files card: which Gen 3 save each GBA socket boots from. State is
    // re-derived from disk + config on every refreshChecks, mirroring the
    // desktop launcher's RefreshSaveSlots.
    private var saveSlotPort2 by mutableStateOf<SaveSlotUiState?>(null)
    private var saveSlotPort3 by mutableStateOf<SaveSlotUiState?>(null)
    private var saveFilesMessage by mutableStateOf<String?>(null)
    private var saveFilesMessageIsError by mutableStateOf(false)

    /**
     * Reads a picked file (extracting the first ROM out of a zip if needed),
     * validates it, and writes it to the app's private GBA folder as a real,
     * memory-mappable file. Returns the absolute path, or null on failure.
     */
    private fun importToPrivateFile(
        uri: android.net.Uri,
        destName: String,
        validate: (ByteArray) -> Boolean
    ): String? {
        return try {
            var bytes = contentResolver.openInputStream(uri)?.use { it.readBytes() } ?: return null
            if (bytes.size >= 4 && bytes[0].toInt() == 0x50 && bytes[1].toInt() == 0x4B) {
                bytes = extractFirstZipEntry(bytes) ?: return null
            }
            if (!validate(bytes)) return null
            val dest = File(DirectoryInitialization.getUserDirectory(), "GBA/$destName")
            dest.parentFile?.mkdirs()
            dest.writeBytes(bytes)
            dest.absolutePath
        } catch (_: Exception) {
            null
        }
    }

    private fun extractFirstZipEntry(zip: ByteArray): ByteArray? {
        java.util.zip.ZipInputStream(zip.inputStream()).use { zis ->
            var entry = zis.nextEntry
            while (entry != null) {
                if (!entry.isDirectory) {
                    val out = zis.readBytes()
                    if (out.isNotEmpty()) return out
                }
                entry = zis.nextEntry
            }
        }
        return null
    }

    /** A GBA ROM carries a fixed 0x96 byte at header offset 0xB2. */
    private fun looksLikeGbaRom(bytes: ByteArray): Boolean =
        bytes.size >= 0xC0 && (bytes[0xB2].toInt() and 0xFF) == 0x96

    private val pickXdFolder =
        registerForActivityResult(ActivityResultContracts.OpenDocumentTree()) { uri ->
            if (uri != null) {
                contentResolver.takePersistableUriPermission(
                    uri,
                    Intent.FLAG_GRANT_READ_URI_PERMISSION
                )
                GameFileCache.addGameFolder(uri.toString())
                GameFileCacheManager.startRescan()
            }
        }

    private val pickGbaBios =
        registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
            if (uri != null) {
                // Copy to a real file path: mGBA memory-maps these, and content://
                // fds are not reliably mappable.
                val path = importToPrivateFile(uri, "gba_bios.bin") { it.size == 16384 }
                if (path != null) {
                    StringSetting.MAIN_GBA_BIOS_PATH.setString(NativeConfig.LAYER_BASE, path)
                    NativeConfig.save(NativeConfig.LAYER_BASE)
                    statusMessage = null
                } else {
                    statusMessage = "That file isn't a 16 KB GBA BIOS."
                }
                refreshChecks()
            }
        }

    private val pickEmeraldRom =
        registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
            if (uri != null) {
                // Copy the ROM into private storage as a real, mmappable file.
                // A content:// URI often yields a non-seekable fd that mGBA
                // silently fails to load, so XD never sees the GBA.
                val path = importToPrivateFile(uri, "EMERALD.gba", ::looksLikeGbaRom)
                if (path == null) {
                    statusMessage = "That doesn't look like a GBA ROM. Use a raw .gba (or a .zip containing one)."
                    refreshChecks()
                    return@registerForActivityResult
                }
                statusMessage = null
                // Same ROM in every linkable slot (ports 2/3 for 1v1, all four for a multi
                // battle), mirroring the desktop XD Netplay config.
                StringSetting.MAIN_GBA_ROM_1.setString(NativeConfig.LAYER_BASE, path)
                StringSetting.MAIN_GBA_ROM_2.setString(NativeConfig.LAYER_BASE, path)
                StringSetting.MAIN_GBA_ROM_3.setString(NativeConfig.LAYER_BASE, path)
                StringSetting.MAIN_GBA_ROM_4.setString(NativeConfig.LAYER_BASE, path)
                NativeConfig.save(NativeConfig.LAYER_BASE)
                refreshChecks()
            }
        }

    // Per-port user-save import (Save Files card). One launcher per socket so
    // the SAF callback knows which device it serves, copying the
    // pickGbaBios/pickEmeraldRom idiom.
    private val pickSaveFilePort2 =
        registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
            if (uri != null) importUserSave(uri, SaveImportBridge.DEVICE_PORT_2)
        }

    private val pickSaveFilePort3 =
        registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
            if (uri != null) importUserSave(uri, SaveImportBridge.DEVICE_PORT_3)
        }

    /**
     * Runs the shared core's import for GBA socket [deviceNumber] on the
     * picked document. The content:// stream is fully drained into memory and
     * written to a REAL temp file first — the ROM-picker idiom — because the
     * core reads plain files (content:// fds are not reliably seekable) and
     * because a SAF stream can silently truncate: the core re-validates the
     * byte count from the copy before anything touches the save slot. The
     * temp file keeps the pick's display name, which is what the core records
     * in the ImportedSave config key for the row's "Imported: X" label. All
     * validation, refusal and no-destruction bookkeeping live in the core;
     * every message shown here arrives user-displayable from it.
     */
    private fun importUserSave(uri: android.net.Uri, deviceNumber: Int) {
        lifecycleScope.launch {
            val outcome = withContext(Dispatchers.IO) {
                var temp: File? = null
                try {
                    val bytes = contentResolver.openInputStream(uri)?.use { it.readBytes() }
                        ?: return@withContext SaveImportBridge.Outcome(
                            false, getString(R.string.xd_saves_read_failed)
                        )
                    // Display name, made safe as a single path component.
                    val name = (ContentHandler.getDisplayName(uri) ?: "imported.sav")
                        .replace('/', '_').replace('\\', '_')
                        .let { if (it.isBlank() || it == "." || it == "..") "imported.sav" else it }
                    val dir = File(cacheDir, "xd_save_import").apply { mkdirs() }
                    val tempFile = File(dir, name)
                    temp = tempFile
                    tempFile.writeBytes(bytes)
                    SaveImportBridge.importUserSave(tempFile.absolutePath, deviceNumber)
                } catch (e: Exception) {
                    SaveImportBridge.Outcome(
                        false, e.message ?: getString(R.string.xd_saves_read_failed)
                    )
                } finally {
                    temp?.delete()
                }
            }
            saveFilesMessage = outcome.message
            saveFilesMessageIsError = !outcome.ok
            refreshChecks()
        }
    }

    /**
     * Puts the bundled team-editor template back into socket [deviceNumber]'s
     * save (shared core; replaced file kept as .bak, .preimport untouched).
     */
    private fun restoreDefaultSave(deviceNumber: Int) {
        lifecycleScope.launch {
            val outcome = withContext(Dispatchers.IO) {
                SaveImportBridge.restoreDefaultSave(deviceNumber)
            }
            saveFilesMessage = if (outcome.ok) {
                getString(R.string.xd_saves_restore_done)
            } else {
                outcome.message
            }
            saveFilesMessageIsError = !outcome.ok
            refreshChecks()
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        installSplashScreen().setKeepOnScreenCondition {
            !DirectoryInitialization.areDolphinDirectoriesReady()
        }
        ThemeHelper.setTheme(this)
        enableEdgeToEdge()
        super.onCreate(savedInstanceState)

        DirectoryInitialization.start(this)
        AfterDirectoryInitializationRunner().runWithLifecycle(this) {
            initialized = true
            // Boundary heal for a killed session's leftovers (an opponent's
            // team in a socket save, a disposable over an import) before
            // anything on this screen reads or seeds the saves. No-op unless
            // leftovers exist.
            SaveImportBridge.healLeftoverSession()
            refreshChecks()
            GameFileCacheManager.startLoad()
        }

        GameFileCacheManager.getGameFiles().observe(this) {
            xdGameFound = GameFileCacheManager.getGameFileByGameId(XD_GAME_ID) != null
        }

        setContent {
            OrreTheme {
                XDLauncherScreen(
                    initialized = initialized,
                    xdGameFound = xdGameFound,
                    emeraldRomSet = emeraldRomSet,
                    teamSavesReady = teamSavesReady,
                    controllerMapped = controllerMapped,
                    biosLinkReady = biosLinkReady,
                    statusMessage = statusMessage,
                    saveSlotPort2 = saveSlotPort2,
                    saveSlotPort3 = saveSlotPort3,
                    saveFilesMessage = saveFilesMessage,
                    saveFilesMessageIsError = saveFilesMessageIsError,
                    onImportSave = { device ->
                        // The SAF picker has no useful MIME type for .sav files;
                        // filter nothing and let the core's validation decide,
                        // like the ROM and BIOS pickers do.
                        if (device == SaveImportBridge.DEVICE_PORT_2) {
                            pickSaveFilePort2.launch(arrayOf("*/*"))
                        } else {
                            pickSaveFilePort3.launch(arrayOf("*/*"))
                        }
                    },
                    onRestoreDefaultSave = { device -> restoreDefaultSave(device) },
                    onPickXdFolder = { pickXdFolder.launch(null) },
                    onPickGbaBios = { pickGbaBios.launch(arrayOf("*/*")) },
                    onPickEmeraldRom = { pickEmeraldRom.launch(arrayOf("*/*")) },
                    onTeamEditor = { TeamEditorActivity.launch(this) },
                    onUseTeam = { TeamEditorActivity.launch(this, it) },
                    onPlayXd = { bootXd() },
                    onPracticeBattle = { bootPractice() },
                    practiceName = practiceName,
                    practiceModelId = practiceModelId,
                    practiceTeam = practiceTeam,
                    onPracticeOpponentChanged = { name, modelId, team ->
                        setPracticeOpponent(name, modelId, team)
                    },
                    onResetPracticeOpponent = {
                        setPracticeOpponent(PRACTICE_DEFAULT_NAME, PRACTICE_DEFAULT_MODEL, "")
                    },
                    onWatchBattle = { bootWatch() },
                    watchRefusal = watchRefusal,
                    onOpenWatch = { watchRefusal = null },
                    watchSetup = watchSetup,
                    onWatchSetupChanged = { storeWatchSetup(it) },
                    modelOptions = modelOptions,
                    musicOptions = musicOptions,
                    venueOptions = venueOptions,
                    hostModelId = hostModelId,
                    guestModelId = guestModelId,
                    musicId = musicId,
                    venueId = venueId,
                    onHostModelChanged = { id ->
                        hostModelId = id
                        BattleStyleBridge.setSelection(BattleStyleBridge.SELECTION_HOST_MODEL, id)
                    },
                    onGuestModelChanged = { id ->
                        guestModelId = id
                        BattleStyleBridge.setSelection(
                            BattleStyleBridge.SELECTION_GUEST_MODEL_FALLBACK, id
                        )
                    },
                    onMusicChanged = { id ->
                        musicId = id
                        BattleStyleBridge.setSelection(BattleStyleBridge.SELECTION_MUSIC, id)
                    },
                    onVenueChanged = { id ->
                        venueId = id
                        BattleStyleBridge.setSelection(BattleStyleBridge.SELECTION_VENUE, id)
                    },
                    formatId = formatId,
                    onFormatChanged = { id ->
                        formatId = id
                        IntSetting.MAIN_XD_FORMAT.setInt(NativeConfig.LAYER_BASE, id)
                        NativeConfig.save(NativeConfig.LAYER_BASE)
                    },
                    timerEnabled = timerEnabled,
                    onTimerEnabledChanged = { on ->
                        timerEnabled = on
                        BooleanSetting.MAIN_XD_TIMER_ENABLED.setBoolean(NativeConfig.LAYER_BASE, on)
                        NativeConfig.save(NativeConfig.LAYER_BASE)
                    },
                    timerTurnSeconds = timerTurnSeconds,
                    onTimerTurnSecondsChanged = { v ->
                        timerTurnSeconds = v
                        IntSetting.MAIN_XD_TIMER_TURN_SECONDS.setInt(NativeConfig.LAYER_BASE, v)
                        NativeConfig.save(NativeConfig.LAYER_BASE)
                    },
                    timerGameMinutes = timerGameMinutes,
                    onTimerGameMinutesChanged = { v ->
                        timerGameMinutes = v
                        IntSetting.MAIN_XD_TIMER_GAME_MINUTES.setInt(NativeConfig.LAYER_BASE, v)
                        NativeConfig.save(NativeConfig.LAYER_BASE)
                    },
                    onBattle = { NetplaySetupActivity.launch(this) },
                    onSearchForMatch = { searchForMatch() },
                    searching = searching,
                    onFindBattles = { FindBattlesActivity.launch(this) },
                    onOpenSettings = {
                        SettingsActivity.launch(this, MenuTag.SETTINGS)
                    },
                    onOpenDolphin = {
                        // Nothing booted from there is a practice battle.
                        BattleStyleBridge.cancelPractice()
                        startActivity(Intent(this, MainActivity::class.java))
                    },
                    onShareDetectLog = { shareDetectLog() },
                    onLastBattle = { openLastBattle() }
                )
            }
        }
    }

    /** Share the GBA-detection diagnostic logs (GBA/gba_detect_*.log in the
     * app's external files dir, which the stock Files app hides on Android
     * 11+) via the FileProvider. One file per session, newest three retained —
     * all are shared together so a failed-attempt/retry pair arrives intact,
     * and the timestamped names say which session is which. */
    private fun shareDetectLog() {
        org.dolphinemu.dolphinemu.features.xdnetplay.SaveImportBridge.flushDetectLog()
        val dir = java.io.File(getExternalFilesDir(null), "GBA")
        val logs = (dir.listFiles { f ->
            f.isFile && f.name.startsWith("gba_detect") && f.name.endsWith(".log")
        } ?: emptyArray()).sortedByDescending { it.name }.take(3) +
            // The newest link trace, when the RecordLinkTraffic tester switch made one.
            (dir.listFiles { f ->
                f.isFile && f.name.startsWith("linktrace_") && f.name.endsWith(".txt")
            } ?: emptyArray()).sortedByDescending { it.name }.take(1) +
            // The newest battle transcript.
            newestBattleSession(dir)
        if (logs.isEmpty()) {
            android.widget.Toast.makeText(
                this, "No detect log yet — boot XD once, then share.",
                android.widget.Toast.LENGTH_LONG).show()
            return
        }
        val uris = ArrayList<android.os.Parcelable>(logs.map {
            androidx.core.content.FileProvider.getUriForFile(this, "$packageName.xdshare", it)
        })
        val send = android.content.Intent(
            android.content.Intent.ACTION_SEND_MULTIPLE).apply {
            type = "text/plain"
            putParcelableArrayListExtra(android.content.Intent.EXTRA_STREAM, uris)
            addFlags(android.content.Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        startActivity(android.content.Intent.createChooser(send, "Share detect logs"))
    }

    /** Every battle record of the newest session (battle_<date>_<time>_<n>), so a set comes whole. */
    private fun newestBattleSession(dir: java.io.File): List<java.io.File> {
        val all = (java.io.File(dir, "Battle Records").listFiles { f ->
            f.isFile && f.name.startsWith("battle_") &&
                (f.name.endsWith(".txt") || f.name.endsWith(".html"))
        } ?: emptyArray()).toList()
        val session = all.maxOfOrNull { it.name.split('_').take(3).joinToString("_") }
            ?: return emptyList()
        return all.filter { it.name.split('_').take(3).joinToString("_") == session }
            .sortedBy { it.name }
    }

    /** Share every battle record of the newest session (a set's replays and logs together). */
    private fun openLastBattle() {
        val files = newestBattleSession(java.io.File(getExternalFilesDir(null), "GBA"))
        if (files.isEmpty()) {
            android.widget.Toast.makeText(
                this, "No battle record yet. One is written after each battle.",
                android.widget.Toast.LENGTH_LONG).show()
            return
        }
        val uris = ArrayList<android.os.Parcelable>(files.map {
            androidx.core.content.FileProvider.getUriForFile(this, "$packageName.xdshare", it)
        })
        val send = android.content.Intent(android.content.Intent.ACTION_SEND_MULTIPLE).apply {
            type = "*/*"
            putParcelableArrayListExtra(android.content.Intent.EXTRA_STREAM, uris)
            addFlags(android.content.Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        startActivity(android.content.Intent.createChooser(send, "Battle records"))
    }

    /** Boot Pokemon XD directly by game ID, bypassing the game picker (which
     * would otherwise default to whatever ISO sorts first in the folder). */
    private fun bootXd() {
        // Not while a netplay room is open: the Battle Style rewrite below would change what
        // this device boots for the room's next battle.
        if (NetplayManager.activeSession?.isClosed == false) {
            statusMessage = "A netplay room is open. Close it to boot solo."
            return
        }
        val xd = GameFileCacheManager.getGameFileByGameId(XD_GAME_ID)
        if (xd != null) {
            // XD arms its GBA detection from the player's own menu navigation;
            // a parked connect screen means the roll missed, and re-entering is
            // the retry. Shown only here on the launcher -- in-game text can't
            // tell a parked entry from innocent menu idling, so it was removed.
            statusMessage = LINK_TIP
            // Netplay hosting writes the Battle Style block in nativeStartGame;
            // a solo boot has to do it here or picks silently apply to nothing.
            BattleStyleBridge.prepareForBoot()
            EmulationActivity.launch(this, xd.getPath(), false)
        } else {
            statusMessage = "Pokémon XD not found — choose the folder with your ISO first."
        }
    }

    /**
     * Boots XD as an offline practice battle: the bot plays GBA 2 with a save of its own. Shared
     * core picks its team and sets this boot's ports; its refusal is shown and nothing boots.
     */
    private fun bootPractice() {
        statusMessage = bootBotBattle(
            "A netplay room is open. Close it to practice.", BattleStyleBridge::preparePracticeBoot
        ) ?: LINK_TIP
    }

    /** The same with the bot on both GBAs. */
    private fun bootWatch() {
        watchRefusal = bootBotBattle(
            "A netplay room is open. Close it to watch a battle.",
            BattleStyleBridge::prepareWatchBoot
        )
    }

    /** Returns why nothing was booted, or null. */
    private fun bootBotBattle(roomOpen: String, prepare: () -> String?): String? {
        if (NetplayManager.activeSession?.isClosed == false) return roomOpen
        val xd = GameFileCacheManager.getGameFileByGameId(XD_GAME_ID)
            ?: return "Pokémon XD not found. Choose the folder with your ISO first."
        // Both GBAs need the Emerald ROM, and the saved ports must be the solo ones.
        if (!ensureGbaConfig()) return "Choose your Emerald ROM in set-up first."
        prepare()?.let { return it }
        EmulationActivity.launch(this, xd.getPath(), false)
        return null
    }

    private fun storeWatchSetup(setup: WatchSetup) {
        watchSetup = setup
        StringSetting.MAIN_XD_WATCH_TEAM_1.setString(NativeConfig.LAYER_BASE, setup.team1)
        StringSetting.MAIN_XD_WATCH_TEAM_2.setString(NativeConfig.LAYER_BASE, setup.team2)
        IntSetting.MAIN_XD_WATCH_MODEL_1.setInt(NativeConfig.LAYER_BASE, setup.model1)
        IntSetting.MAIN_XD_WATCH_MODEL_2.setInt(NativeConfig.LAYER_BASE, setup.model2)
        IntSetting.MAIN_XD_WATCH_MUSIC.setInt(NativeConfig.LAYER_BASE, setup.music)
        IntSetting.MAIN_XD_WATCH_VENUE.setInt(NativeConfig.LAYER_BASE, setup.venue)
        NativeConfig.save(NativeConfig.LAYER_BASE)
    }

    private fun setPracticeOpponent(name: String, modelId: Int, team: String) {
        practiceName = name
        practiceModelId = modelId
        practiceTeam = team
        StringSetting.MAIN_XD_PRACTICE_NAME.setString(NativeConfig.LAYER_BASE, name)
        IntSetting.MAIN_XD_PRACTICE_MODEL.setInt(NativeConfig.LAYER_BASE, modelId)
        StringSetting.MAIN_XD_PRACTICE_TEAM.setString(NativeConfig.LAYER_BASE, team)
        NativeConfig.save(NativeConfig.LAYER_BASE)
    }

    /**
     * One-button matchmaking: look for someone already waiting and join them;
     * if nobody is, host a public room and wait to be found. The desktop twin
     * is XDLauncherDialog::OnSearchForMatch — same selection rule
     * (XdMatchmaker.pickMatch), same published room name.
     *
     * The index call is blocking HTTP, so it runs on Dispatchers.IO; every
     * status update lands back on the main thread through the normal Compose
     * state write.
     */
    private fun searchForMatch() {
        if (searching) return

        val xd = GameFileCacheManager.getGameFileByGameId(XD_GAME_ID)
        if (xd == null) {
            statusMessage = "Pokémon XD not found — choose the folder with your ISO first."
            return
        }
        if (!biosLinkReady) {
            statusMessage =
                "The official GBA BIOS is required — XD cannot detect the GBA without it."
            return
        }

        searching = true
        statusMessage = "Searching for an open battle…"

        lifecycleScope.launch {
            val sessions = withContext(Dispatchers.IO) {
                try {
                    NetPlayIndexBridge.listSessions()
                } catch (_: Throwable) {
                    null
                }
            }

            // "Could not reach the index" is not "nobody is playing". Hosting
            // on a network error would strand the user in an unlistable room.
            if (sessions == null) {
                searching = false
                statusMessage =
                    "Could not reach the session list. Check your connection, then try again."
                return@launch
            }

            val match = XdMatchmaker.pickMatch(sessions)
            if (match != null) {
                joinMatch(match)
            } else {
                statusMessage = "No open battles found — hosting one. " +
                    "Your room is listed publicly; wait here for an opponent."
                XdMatchmaker.applyHostConfig()
                searching = false
                NetplaySetupActivity.launch(this@XDLauncherActivity)
            }
        }
    }

    /**
     * Joins an auto-matched room. Mirrors FindBattlesActivity.join() minus the
     * password path — XdMatchmaker.pickMatch() never returns a password room,
     * so there is no encrypted server id to unwrap here.
     */
    private suspend fun joinMatch(session: LobbySession) {
        statusMessage = "Found \"${session.name}\" — joining…"
        XdMatchmaker.applyJoinConfig(session)
        NativeConfig.save(NativeConfig.LAYER_BASE)

        var errorForwarding: Job? = null
        try {
            // NetplaySession's UI callbacks need the game list; wait like
            // NetplaySetupViewModel.connect() does.
            GameFileCacheManager.isLoading().asFlow().first { it == false }

            val netplaySession = NetplayManager.createSession()
            errorForwarding = netplaySession.connectionErrors
                .onEach { statusMessage = it }
                .launchIn(lifecycleScope)

            if (netplaySession.join()) {
                statusMessage = null
                NetplayActivity.launch(this)
            } else {
                statusMessage = "Could not connect to \"${session.name}\". " +
                    "It may have just closed — tap Search for Match again."
            }
        } finally {
            errorForwarding?.cancel()
            searching = false
        }
    }

    override fun onResume() {
        super.onResume()
        if (DirectoryInitialization.areDolphinDirectoriesReady()) {
            initialized = true
            // A practice boot the player backed out of must not carry into another boot.
            BattleStyleBridge.cancelPractice()
            refreshChecks()
        }
    }

    /**
     * mGBA memory-maps the ROM and BIOS, which content:// fds don't support,
     * and File::Exists() returns false for content:// so GBACore falls back to
     * the joybus-less bundled BIOS. Migrate any stored content:// path to a
     * real file so both actually load — no re-pick needed.
     */
    private fun migrateContentPaths() {
        migrateOne(StringSetting.MAIN_GBA_BIOS_PATH, "gba_bios.bin")
        // Ports 2/3 only: they are where the Emerald dump is picked. Ports 1/4 could hold another
        // game from the system picker, which must never overwrite EMERALD.gba; ensureGbaConfig
        // points them at the Emerald copy anyway.
        migrateOne(StringSetting.MAIN_GBA_ROM_2, "EMERALD.gba")
        migrateOne(StringSetting.MAIN_GBA_ROM_3, "EMERALD.gba")
    }

    private fun migrateOne(setting: StringSetting, destName: String) {
        val cur = setting.string
        if (!cur.startsWith("content://")) return
        try {
            val bytes = contentResolver.openInputStream(android.net.Uri.parse(cur))
                ?.use { it.readBytes() } ?: return
            val dest = File(DirectoryInitialization.getUserDirectory(), "GBA/$destName")
            dest.parentFile?.mkdirs()
            dest.writeBytes(bytes)
            setting.setString(NativeConfig.LAYER_BASE, dest.absolutePath)
            NativeConfig.save(NativeConfig.LAYER_BASE)
        } catch (_: Exception) {
            // Permission may have lapsed; the checklist picker re-copies correctly.
        }
    }

    private fun refreshChecks() {
        // Battle-style tables are static native data — fetch once; selections
        // re-read every refresh so an external config change is reflected.
        if (modelOptions.isEmpty()) {
            modelOptions = BattleStyleBridge.modelTable()
            musicOptions = BattleStyleBridge.musicTable()
            venueOptions = BattleStyleBridge.venueTable()
        }
        hostModelId = BattleStyleBridge.getSelection(BattleStyleBridge.SELECTION_HOST_MODEL)
        guestModelId =
            BattleStyleBridge.getSelection(BattleStyleBridge.SELECTION_GUEST_MODEL_FALLBACK)
        musicId = BattleStyleBridge.getSelection(BattleStyleBridge.SELECTION_MUSIC)
        venueId = BattleStyleBridge.getSelection(BattleStyleBridge.SELECTION_VENUE)
        formatId = IntSetting.MAIN_XD_FORMAT.int
        timerEnabled = BooleanSetting.MAIN_XD_TIMER_ENABLED.boolean
        timerTurnSeconds = IntSetting.MAIN_XD_TIMER_TURN_SECONDS.int
        timerGameMinutes = IntSetting.MAIN_XD_TIMER_GAME_MINUTES.int
        practiceName = StringSetting.MAIN_XD_PRACTICE_NAME.string
        practiceModelId = IntSetting.MAIN_XD_PRACTICE_MODEL.int
        practiceTeam = StringSetting.MAIN_XD_PRACTICE_TEAM.string
        watchSetup = WatchSetup(
            team1 = StringSetting.MAIN_XD_WATCH_TEAM_1.string,
            team2 = StringSetting.MAIN_XD_WATCH_TEAM_2.string,
            model1 = IntSetting.MAIN_XD_WATCH_MODEL_1.int,
            model2 = IntSetting.MAIN_XD_WATCH_MODEL_2.int,
            music = IntSetting.MAIN_XD_WATCH_MUSIC.int,
            venue = IntSetting.MAIN_XD_WATCH_VENUE.int
        )
        migrateContentPaths()
        emeraldRomSet = ensureGbaConfig()
        xdGameFound = GameFileCacheManager.getGameFileByGameId(XD_GAME_ID) != null
        teamSavesReady = if (emeraldRomSet) seedTeamSaves() else false
        seedVsModeGci()
        controllerMapped = try {
            AutoMapper.isMapped() || AutoMapper.autoMap()
        } catch (_: Exception) {
            false
        }
        biosLinkReady = checkOfficialBios()
        refreshSaveSlots()
    }

    /** Mirror of the desktop launcher's RefreshSaveSlots for the Save Files card. */
    private fun refreshSaveSlots() {
        saveSlotPort2 = describeSaveSlot(
            SaveImportBridge.DEVICE_PORT_2, StringSetting.MAIN_XD_IMPORTED_SAVE_2
        )
        saveSlotPort3 = describeSaveSlot(
            SaveImportBridge.DEVICE_PORT_3, StringSetting.MAIN_XD_IMPORTED_SAVE_3
        )
    }

    /**
     * What the Save Files row for GBA socket [deviceNumber] should show. The
     * ImportedSave config key only remembers the picked file's NAME for
     * display; the authoritative "an import happened" signal is the .preimport
     * backup (SaveImport.hasImportBackup), so the restore action also unlocks
     * when the key was lost but the backup proves an import occurred. Game and
     * trainer are parsed from the save file itself, so the row cannot disagree
     * with what would actually boot.
     */
    private fun describeSaveSlot(deviceNumber: Int, importedKey: StringSetting): SaveSlotUiState {
        // Same ROM resolution as the shared core (SaveImport/TeamInjector):
        // the socket's own ROM, falling back to the other socket's.
        val preferred = if (deviceNumber == SaveImportBridge.DEVICE_PORT_2) {
            StringSetting.MAIN_GBA_ROM_2.string
        } else {
            StringSetting.MAIN_GBA_ROM_3.string
        }
        val fallback = if (deviceNumber == SaveImportBridge.DEVICE_PORT_2) {
            StringSetting.MAIN_GBA_ROM_3.string
        } else {
            StringSetting.MAIN_GBA_ROM_2.string
        }
        val rom = listOf(preferred, fallback)
            .firstOrNull { it.isNotEmpty() && File(it).exists() }
            ?: return SaveSlotUiState(
                stateText = getString(R.string.xd_saves_state_no_rom),
                restoreEnabled = false
            )

        val savesDir = File(
            DirectoryInitialization.getUserDirectory(),
            "GBA" + File.separator + "Saves"
        )
        val save = File(SaveNaming.deriveSavePath(savesDir.path, rom, deviceNumber))
        val importedName = importedKey.string
        val restoreEnabled = SaveImport.hasImportBackup(save) || importedName.isNotEmpty()
        if (!save.exists()) {
            return SaveSlotUiState(
                stateText = getString(R.string.xd_saves_state_not_installed),
                restoreEnabled = restoreEnabled
            )
        }

        var text = if (importedName.isEmpty()) {
            getString(R.string.xd_saves_state_default)
        } else {
            getString(R.string.xd_saves_state_imported, importedName)
        }
        text += try {
            val parsed = EmeraldSave(save.readBytes())
            getString(
                R.string.xd_saves_state_game_trainer,
                EmeraldSave.detectGame(parsed).displayName,
                parsed.trainerName
            )
        } catch (_: Exception) {
            // A parse failure (hand-edited file, mid-write crash) is worth
            // surfacing here instead of hiding.
            getString(R.string.xd_saves_state_unreadable)
        }
        return SaveSlotUiState(stateText = text, restoreEnabled = restoreEnabled)
    }

    /**
     * XD/Colosseum GBA link only works with the official GBA BIOS boot
     * handshake; the open-source BIOS bundled for Game Boy Player use has no
     * joybus code. Verify whichever BIOS Dolphin would actually load.
     */
    private fun checkOfficialBios(): Boolean {
        return try {
            val configured = StringSetting.MAIN_GBA_BIOS_PATH.string
            val bytes: ByteArray? = when {
                configured.startsWith("content://") ->
                    contentResolver.openInputStream(android.net.Uri.parse(configured))
                        ?.use { it.readBytes() }
                configured.isNotEmpty() -> File(configured).takeIf { it.exists() }?.readBytes()
                else -> {
                    val userBios = File(DirectoryInitialization.getUserDirectory(), "GBA/gba_bios.bin")
                    if (userBios.exists()) userBios.readBytes() else null
                }
            }
            if (bytes == null || bytes.size != 16384) return false
            val sha1 = MessageDigest.getInstance("SHA-1").digest(bytes)
                .joinToString("") { "%02x".format(it) }
            sha1 == OFFICIAL_GBA_BIOS_SHA1
        } catch (_: Exception) {
            false
        }
    }

    /**
     * Force the XD GBA-link config on every launch rather than trusting
     * Dolphin's settings to persist (they were observed reverting to blank
     * across restarts): point both linkable GBA slots at the copied Emerald
     * ROM and set ports 2/3 to Emulated GBA (SIDevice 13). Runs before the
     * user can boot XD, so the cores are configured at boot — never a fragile
     * mid-game change. Returns true when a valid Emerald ROM is configured.
     */
    private fun ensureGbaConfig(): Boolean {
        val copied = File(DirectoryInitialization.getUserDirectory(), "GBA/EMERALD.gba")
        val romPath = when {
            copied.exists() -> copied.absolutePath
            else -> {
                val existing = StringSetting.MAIN_GBA_ROM_2.string
                    .ifEmpty { StringSetting.MAIN_GBA_ROM_3.string }
                if (existing.isNotEmpty() && !existing.startsWith("content://") &&
                    File(existing).exists()) existing else null
            }
        } ?: return false

        var changed = false
        // Every linkable slot: ports 2/3 for 1v1, all four for a multi battle.
        for (setting in listOf(
            StringSetting.MAIN_GBA_ROM_1, StringSetting.MAIN_GBA_ROM_2,
            StringSetting.MAIN_GBA_ROM_3, StringSetting.MAIN_GBA_ROM_4
        )) {
            if (setting.string != romPath) {
                setting.setString(NativeConfig.LAYER_BASE, romPath); changed = true
            }
        }
        // XD's GBA-vs-GBA mode is a two-player battle, so it wants a GBA on
        // BOTH socket 2 (SIDevice1) and socket 3 (SIDevice2) — XD is the peer
        // for both. Enable both; each links in turn (the not-yet-probed one
        // just cycles its boot screen until XD asks for it). Solo = control
        // both locally by switching the visible GBA screen.
        if (IntSetting.MAIN_SI_DEVICE_1.int != 13) {
            IntSetting.MAIN_SI_DEVICE_1.setInt(NativeConfig.LAYER_BASE, 13); changed = true
        }
        if (IntSetting.MAIN_SI_DEVICE_2.int != 13) {
            IntSetting.MAIN_SI_DEVICE_2.setInt(NativeConfig.LAYER_BASE, 13); changed = true
        }
        // The 1v1 link wants a plain pad on port 1, not XD Multi (14). A solo multi battle (format
        // Multi while the MultiEnabled flag is on, as the native side requires) keeps it, with a
        // GBA on port 4 as well. Any other launch takes that fourth GBA back.
        val multiSolo = IntSetting.MAIN_SI_DEVICE_0.int == 14 &&
            IntSetting.MAIN_XD_FORMAT.int == FormatBridge.FORMAT_MULTI &&
            FormatBridge.multiEnabled()
        if (multiSolo) {
            if (IntSetting.MAIN_SI_DEVICE_3.int != 13) {
                IntSetting.MAIN_SI_DEVICE_3.setInt(NativeConfig.LAYER_BASE, 13); changed = true
            }
        } else {
            if (IntSetting.MAIN_SI_DEVICE_0.int == 14) {
                IntSetting.MAIN_SI_DEVICE_0.setInt(NativeConfig.LAYER_BASE, 6); changed = true
            }
            if (IntSetting.MAIN_SI_DEVICE_3.int == 13) {
                IntSetting.MAIN_SI_DEVICE_3.setInt(NativeConfig.LAYER_BASE, 0); changed = true
            }
        }
        // Cheats are DERIVED state for XD sessions: shared core's
        // PrepareForStart turns MAIN_ENABLE_CHEATS on exactly when the session
        // needs the AR engine (a Battle Style/rules block, or Format = OU, the
        // pick that replaced the old standalone "$XD OU Fixes" switch) and off
        // otherwise; the host's value syncs to the guest in netplay. Don't
        // force them on here.
        // PBR mode turns the touch overlay on for the Wii Remote pointer. XD is
        // played with the handheld's physical buttons, so put it back.
        if (BooleanSetting.MAIN_SHOW_INPUT_OVERLAY.boolean) {
            BooleanSetting.MAIN_SHOW_INPUT_OVERLAY.setBoolean(NativeConfig.LAYER_BASE, false)
            changed = true
        }
        // When hosting, netplay defaults its game to the FIRST entry in the
        // GameCube library (setInitialGame -> gameFiles.firstOrNull()), which is
        // whatever sorts first (e.g. Call of Duty), not XD. Pin the netplay game
        // to Pokemon XD so the host lands on it automatically; the lobby's game
        // row can still change it.
        if (StringSetting.NETPLAY_GAME.string != XD_GAME_ID) {
            StringSetting.NETPLAY_GAME.setString(NativeConfig.LAYER_BASE, XD_GAME_ID); changed = true
        }
        if (changed) {
            NativeConfig.save(NativeConfig.LAYER_BASE)
        }
        return true
    }

    /**
     * Places the bundled dummy team saves where Dolphin expects the netplay
     * GBA saves, so hosting works out of the box. Never overwrites.
     */
    // Mirror of desktop's XDNetplay::SeedVsModeGci (XDNetplayConfig.cpp): put
    // the bundled VS-mode memory-card save into GC/USA/Card A once, never
    // overwriting, so a fresh install boots XD with VS mode ready instead of a
    // new-game screen. The source is the build-time Sys asset tree (the jni
    // CMakeLists copies Data/Sys into assets/Sys for every APK), the same
    // file desktop reads from its Sys directory. Written via temp + atomic
    // rename so a copy interrupted mid-write can never leave a truncated file
    // that the exists() guard would then keep forever. Failure is non-fatal
    // -- the player can still start a story save; retried on every refresh.
    private fun seedVsModeGci() {
        val cardDir = File(
            DirectoryInitialization.getUserDirectory(),
            "GC" + File.separator + "USA" + File.separator + "Card A"
        )
        val target = File(cardDir, "01-GXXE-PokemonXD.gci")
        val tmp = File(cardDir, "01-GXXE-PokemonXD.gci.tmp")
        try {
            if (target.exists()) return
            cardDir.mkdirs()
            assets.open("Sys/XDNetplay/01-GXXE-PokemonXD.gci").use { input ->
                tmp.outputStream().use { input.copyTo(it) }
            }
            if (!tmp.renameTo(target)) tmp.delete()
        } catch (_: Exception) {
            // Missing asset or storage hiccup: drop the partial temp so the
            // next refresh retries cleanly.
            tmp.delete()
        }
    }

    private fun seedTeamSaves(): Boolean {
        val rom = StringSetting.MAIN_GBA_ROM_2.string
            .ifEmpty { StringSetting.MAIN_GBA_ROM_3.string }
        if (rom.isEmpty()) return false
        return try {
            val savesDir = File(
                DirectoryInitialization.getUserDirectory(),
                "GBA" + File.separator + "Saves"
            )
            savesDir.mkdirs()
            var allPresent = true
            for (role in TeamRole.entries) {
                val target = File(SaveNaming.deriveSavePath(savesDir.path, rom, role.deviceNumber))
                if (!target.exists()) {
                    assets.open(role.templateAsset).use { input ->
                        target.outputStream().use { input.copyTo(it) }
                    }
                }
                allPresent = allPresent && target.exists()
            }
            allPresent
        } catch (_: Exception) {
            // Non-fatal: the team editor can still create saves on demand.
            false
        }
    }

    companion object {
        const val XD_GAME_ID = "GXXE01"
        const val OFFICIAL_GBA_BIOS_SHA1 = "300c20df6731a33952ded8c436f7f186d25d3492"

        // Same as shared core's PracticeBattle::DEFAULT_NAME and DEFAULT_MODEL (Robo Groudon).
        const val PRACTICE_DEFAULT_NAME = "CHOBOT"
        const val PRACTICE_DEFAULT_MODEL = 0x2A

        private const val LINK_TIP =
            "Tip: a GBA links within seconds of entering the connect screen. " +
                "If ~20s pass with nothing, press B and re-enter - each entry is a fresh try."

        @JvmStatic
        fun launch(context: Context) {
            context.startActivity(Intent(context, XDLauncherActivity::class.java))
        }
    }
}
