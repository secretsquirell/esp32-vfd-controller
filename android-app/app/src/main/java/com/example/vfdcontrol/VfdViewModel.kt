package com.example.vfdcontrol

import android.app.Application
import android.content.Context
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import org.json.JSONObject

/** The controller's hotspot address out of the box (AP_IP in config.h). */
const val DEFAULT_HOTSPOT_IP = "192.168.50.1"

data class Settings(val host: String = DEFAULT_HOTSPOT_IP, val port: Int = 8080, val token: String = "")

/** How the Run / Monitor buttons in the top bar are drawn. */
enum class NavStyle(val label: String) { ICONS("Icons only"), TEXT("Text only"), BOTH("Icon with text") }

data class UiState(
    /** The drive answers the controller. */
    val connected: Boolean = false,
    /** The controller answers the app. */
    val reachable: Boolean = false,
    val status: JSONObject = JSONObject(),
    val profile: String = "",
    val firmwareVersion: String = "",   // the controller's, from /api/meta (empty on older firmware)
    val doBits: List<String> = emptyList(),
    val initActions: List<String> = emptyList(),
    /** The drive the controller was built for (its drive file), or null until loaded / on old firmware. */
    val drive: DriveInfo? = null,
    val driveError: String? = null,
    val message: String? = null,
    /** The controller is new: it has no API token yet, so the app shows the first-time setup. */
    val setupRequired: Boolean = false,
    /** Last frequency saved on the controller (Hz), loaded each time the app connects. */
    val lastHz: Double? = null,
    /** Goes up each time settings are loaded from the controller, so screens can re-sync. */
    val settingsEpoch: Int = 0,
)

/** What happened when the user last pressed Save & connect. */
data class ConnectCheck(val state: State, val text: String) {
    enum class State { CHECKING, OK, FAILED }
}

/** One controller log line: sequence number, seconds since the controller started, text. */
data class LogLine(val n: Long, val t: Long, val s: String)

/** Drive settings screen state: raw values by parameter code. */
data class ParamState(
    val values: Map<String, Int> = emptyMap(),
    val errors: Map<String, String> = emptyMap(),
    val reading: Boolean = false,
    val writing: String? = null,
    val lastRead: Long = 0L,
    val note: String? = null,
)

class VfdViewModel(app: Application) : AndroidViewModel(app) {
    private val prefs = app.getSharedPreferences("vfd", Context.MODE_PRIVATE)

    private val _settings = MutableStateFlow(
        Settings(
            prefs.getString("host", DEFAULT_HOTSPOT_IP)!!,
            prefs.getInt("port", 8080),
            prefs.getString("token", "")!!,
        )
    )
    val settings: StateFlow<Settings> = _settings

    private val _navStyle = MutableStateFlow(
        runCatching { NavStyle.valueOf(prefs.getString("navStyle", NavStyle.BOTH.name)!!) }.getOrDefault(NavStyle.BOTH)
    )
    val navStyle: StateFlow<NavStyle> = _navStyle

    fun setNavStyle(style: NavStyle) {
        prefs.edit().putString("navStyle", style.name).apply()
        _navStyle.value = style
    }

    private val _ui = MutableStateFlow(UiState())
    val ui: StateFlow<UiState> = _ui

    private val _params = MutableStateFlow(ParamState())
    val params: StateFlow<ParamState> = _params

    private var api = VfdApi(_settings.value.host, _settings.value.port, _settings.value.token)
    private var loops: Job? = null

    /** Result of the last "Save & connect": shown under the button so the user sees whether it worked. */
    private val _connectCheck = MutableStateFlow<ConnectCheck?>(null)
    val connectCheck: StateFlow<ConnectCheck?> = _connectCheck

    fun saveSettings(s: Settings) {
        prefs.edit().putString("host", s.host).putInt("port", s.port).putString("token", s.token).apply()
        _settings.value = s
        val newApi = VfdApi(s.host, s.port, s.token)
        api = newApi
        _ui.value = _ui.value.copy(reachable = false)
        _params.value = ParamState()
        start()
        val where = "${s.host}:${s.port}"
        _connectCheck.value = ConnectCheck(ConnectCheck.State.CHECKING, "Connecting to $where…")
        viewModelScope.launch {
            // Try for up to ~6 s: right after joining a WiFi network the first requests often fail.
            var last: Exception? = null
            repeat(3) { attempt ->
                if (api !== newApi) return@launch  // settings changed again meanwhile
                try {
                    val st = newApi.status()
                    val name = runCatching { newApi.meta().optString("drive_name") }.getOrNull()
                        ?.ifEmpty { null } ?: st.optString("profile").ifEmpty { "the controller" }
                    val drive = if (st.optBoolean("online")) "The drive is answering."
                        else "The controller answers, but the drive doesn't (${st.optString("error", "offline")})."
                    _connectCheck.value = ConnectCheck(ConnectCheck.State.OK, "Connected to $where ($name). $drive")
                    return@launch
                } catch (e: ApiException) {
                    // The controller answered but refused: retrying won't help.
                    _connectCheck.value = if (e.setupRequired)
                        ConnectCheck(ConnectCheck.State.OK, "Connected to $where. This controller is new: finish the first-time setup.")
                    else ConnectCheck(ConnectCheck.State.FAILED,
                        "$where answered but refused: ${e.message}. Check the API token.")
                    return@launch
                } catch (e: Exception) {
                    last = e
                    if (attempt < 2) delay(2000)
                }
            }
            if (api === newApi) _connectCheck.value = ConnectCheck(ConnectCheck.State.FAILED,
                "No answer from $where (${last?.message ?: "timeout"}). Check that this device is on the controller's " +
                    "WiFi (or the same network) and that the address and port are right.")
        }
    }

    /** Called when the app comes to the foreground. Polls status and sends heartbeats. */
    fun start() {
        loops?.cancel()
        // Coming back to the foreground counts as a new connection: reload the saved settings.
        _ui.value = _ui.value.copy(reachable = false)
        loops = viewModelScope.launch {
            // Heartbeat: if this stops (app backgrounded, WiFi lost) the controller stops the motor.
            launch {
                while (isActive) {
                    runCatching { api.heartbeat() }
                    delay(500)
                }
            }
            launch {
                // The controller answers one request at a time, so a status poll can time out while it is
                // busy (reading drive settings, scanning WiFi). Only call it unreachable after two misses
                // in a row; while the Drive page is reading settings, misses are expected and ignored.
                var misses = 0
                while (isActive) {
                    try {
                        val st = api.status()
                        misses = 0
                        val wasReachable = _ui.value.reachable && !_ui.value.setupRequired
                        _ui.value = _ui.value.copy(connected = st.optBoolean("online", false), reachable = true,
                            status = st, setupRequired = false,
                            message = if (_ui.value.message?.startsWith("Controller refused") == true) null else _ui.value.message)
                        if (!wasReachable) onConnected()
                    } catch (e: ApiException) {
                        misses = 0
                        _ui.value = if (e.setupRequired)
                            _ui.value.copy(setupRequired = true, reachable = true, connected = false, message = null)
                        else _ui.value.copy(setupRequired = false, reachable = true, connected = false,
                            message = "Controller refused: ${e.message}")
                    } catch (e: Exception) {
                        misses++
                        if (misses >= 2 && !_params.value.reading)
                            _ui.value = _ui.value.copy(connected = false, reachable = false,
                                message = "Controller unreachable: ${e.message}")
                    }
                    delay(500)
                }
            }
        }
    }

    /** Called when the app goes to the background. Heartbeats stop, so a running motor will stop. */
    fun stop() {
        loops?.cancel()
    }

    /** Each time the controller becomes reachable: load drive info and the saved settings. */
    private fun onConnected() {
        viewModelScope.launch {
            loadMeta()
            loadSettings()
        }
    }

    private suspend fun loadMeta() {
        runCatching { api.meta() }.onSuccess { m ->
            val bits = m.getJSONArray("do_bits").let { a -> List(a.length()) { a.getString(it) } }
            val inits = m.getJSONArray("init_actions").let { a -> List(a.length()) { a.getString(it) } }
            _ui.value = _ui.value.copy(profile = m.optString("profile"), doBits = bits, initActions = inits,
                firmwareVersion = m.optString("firmware_version"))
        }
        // Only fetch the drive file again when the controller reports a different drive.
        if (_ui.value.drive?.id == _ui.value.profile && _ui.value.profile.isNotEmpty()) return
        runCatching { DriveInfo.parse(api.drive()) }
            .onSuccess { _ui.value = _ui.value.copy(drive = it, driveError = null) }
            .onFailure { _ui.value = _ui.value.copy(drive = null, driveError = it.message ?: "could not load the drive file") }
    }

    private suspend fun loadSettings() {
        try {
            val s = api.settings()
            val hz = s.optDouble("last_hz", Double.NaN)
            _ui.value = _ui.value.copy(
                lastHz = if (hz.isNaN()) null else hz,
                settingsEpoch = _ui.value.settingsEpoch + 1,
                message = if (_ui.value.message?.startsWith("Controller unreachable") == true) null else _ui.value.message,
            )
        } catch (e: Exception) {
            // Older firmware without /api/settings: fall back to the setpoint in the status.
            _ui.value = _ui.value.copy(settingsEpoch = _ui.value.settingsEpoch + 1)
        }
    }

    private fun act(label: String, block: suspend () -> Unit) {
        viewModelScope.launch {
            try {
                block()
                _ui.value = _ui.value.copy(message = null)
            } catch (e: Exception) {
                _ui.value = _ui.value.copy(message = "$label failed: ${e.message}")
            }
        }
    }

    fun command(cmd: String) = act(cmd) { api.command(cmd) }

    fun setFrequency(hz: Double) = act("Set frequency") {
        val r = api.setFrequencyHz(hz)
        val saved = r.optDouble("last_hz", hz)
        _ui.value = _ui.value.copy(lastHz = saved)
    }

    /** Save the speed display settings on the controller; [done] gets null on success or the error. */
    fun setRpm(motorRpm: Double, motorHz: Double, spindleRpm: Double, note: String, done: (String?) -> Unit) {
        viewModelScope.launch {
            try {
                val r = api.setRpm(motorRpm, motorHz, spindleRpm, note)
                r.optJSONObject("rpm")?.let { _ui.value = _ui.value.copy(status = JSONObject(_ui.value.status.toString()).put("rpm", it)) }
                done(null)
            } catch (e: Exception) {
                done(e.message ?: "failed")
            }
        }
    }

    /** Save the heartbeat timeout on the controller; [done] gets null on success or the error. */
    fun setHeartbeatTimeout(seconds: Double, done: (String?) -> Unit) {
        viewModelScope.launch {
            try {
                val r = api.setHeartbeatTimeout(seconds)
                _ui.value = _ui.value.copy(status = JSONObject(_ui.value.status.toString())
                    .put("heartbeat_timeout_s", r.optDouble("heartbeat_timeout_s", seconds)))
                done(null)
            } catch (e: Exception) {
                done(e.message ?: "failed")
            }
        }
    }

    fun setDo(name: String, on: Boolean) = act("Output $name") { api.setDigitalOutput(name, on) }
    fun setAo(ch: String, pct: Double) = act("Analog $ch") { api.setAnalogOutput(ch, pct) }
    fun unlock(pw: Int) = act("Unlock") { api.unlock(pw) }
    fun init(action: String) = act(action) { api.init(action) }

    fun readParam(code: String, onResult: (Int) -> Unit) = act("Read $code") { onResult(api.readParam(code)) }
    fun writeParam(code: String, value: Int, persist: Boolean) =
        act("Write $code") { api.writeParam(code, value, persist) }

    // ---------------------------------------------------------------- drive settings screen

    /** Read every parameter on the Drive settings screen, a few per request. */
    fun readAllParams(codes: List<String>) {
        if (_params.value.reading) return
        viewModelScope.launch {
            _params.value = _params.value.copy(reading = true, note = null)
            val values = _params.value.values.toMutableMap()
            val errors = mutableMapOf<String, String>()
            var note: String? = null
            try {
                // Small batches: the controller can't answer anything else (status, heartbeats) while it
                // reads, and drives that answer one register at a time take ~50 ms per setting.
                for (chunk in codes.chunked(6)) {
                    val r = api.readParams(chunk)
                    r.optJSONObject("values")?.let { v -> v.keys().forEach { k -> values[k] = v.getInt(k) } }
                    r.optJSONObject("errors")?.let { e -> e.keys().forEach { k -> errors[k] = e.getString(k) } }
                    _params.value = _params.value.copy(values = values.toMap(), errors = errors.toMap())
                    if (r.optBoolean("stopped_early")) {
                        note = "The drive stopped answering part-way through. Check the RS-485 link and read again."
                        break
                    }
                }
            } catch (e: Exception) {
                note = "Read failed: ${e.message}"
            }
            _params.value = _params.value.copy(values = values.toMap(), errors = errors.toMap(), reading = false,
                lastRead = System.currentTimeMillis(), note = note)
        }
    }

    /** Write one parameter, then read it back so the screen shows what the drive really holds. */
    fun writeParamVerified(def: ParamDef, raw: Int, onDone: (String?) -> Unit) {
        viewModelScope.launch {
            _params.value = _params.value.copy(writing = def.code)
            val result: String? = try {
                // Settings must survive a power-off: on drives with separate RAM / EEPROM writes, save them.
                api.writeParam(def.code, raw, true)
                val back = api.readParam(def.code)
                _params.value = _params.value.copy(values = _params.value.values + (def.code to back),
                    errors = _params.value.errors - def.code)
                if (back == raw) null else "The drive kept ${def.format(back)} instead of ${def.format(raw)}."
            } catch (e: Exception) {
                e.message ?: "Write failed"
            }
            _params.value = _params.value.copy(writing = null)
            onDone(result)
        }
    }

    // ---------------------------------------------------------------- log viewer

    private val _log = MutableStateFlow<List<LogLine>>(emptyList())
    val log: StateFlow<List<LogLine>> = _log
    private var logNext = 0L

    /** Fetch new log lines. Returns true if the controller has more waiting. */
    suspend fun fetchLog(): Boolean {
        val j = try { api.log(logNext) } catch (e: Exception) { return false }
        val next = j.optLong("next", logNext)
        if (next < logNext) { logNext = 0; return true }  // controller restarted
        val arr = j.optJSONArray("lines") ?: return false
        if (arr.length() > 0) {
            val added = List(arr.length()) { i ->
                val o = arr.getJSONObject(i)
                LogLine(o.optLong("n"), o.optLong("t"), o.optString("s"))
            }
            _log.value = (_log.value + added).takeLast(500)
        }
        logNext = next
        return j.optBoolean("more")
    }

    fun clearLog() { _log.value = emptyList() }

    // ---------------------------------------------------------------- controller WiFi

    suspend fun wifi(): JSONObject = api.wifi()

    suspend fun scanWifi(): List<JSONObject> {
        val a = api.wifiScan().optJSONArray("networks") ?: return emptyList()
        return List(a.length()) { a.getJSONObject(it) }
    }

    suspend fun setWifi(mode: String, ssid: String, password: String?, hotspotIp: String,
                        hotspotPassword: String? = null): JSONObject =
        api.setWifi(mode, if (mode != "hotspot") ssid else null, if (mode != "hotspot") password else null,
            if (mode != "client") hotspotIp else null, if (mode != "client") hotspotPassword else null)

    // ---------------------------------------------------------------- first-run setup and token

    /** Set up a new controller: choose its token (and hotspot password), then use that token. */
    suspend fun firstSetup(token: String, hotspotPassword: String?): JSONObject {
        val j = api.setup(token, hotspotPassword)
        saveSettings(_settings.value.copy(token = token))
        return j
    }

    /** Change the controller's token, then use the new one. */
    suspend fun changeToken(newToken: String) {
        api.changeToken(newToken)
        saveSettings(_settings.value.copy(token = newToken))
    }

    // ---------------------------------------------------------------- drive choice

    suspend fun drives(): JSONObject = api.drives()

    /** Choose the drive; the controller restarts, so the drive description is loaded again afterwards. */
    suspend fun selectDrive(id: String, address: Int): JSONObject {
        val j = api.selectDrive(id, address)
        _ui.value = _ui.value.copy(drive = null, profile = "")
        _params.value = ParamState()
        return j
    }

    suspend fun uploadDrive(text: String): JSONObject = api.uploadDrive(text)
    suspend fun deleteDrive(id: String): JSONObject = api.deleteDrive(id)

    fun clearMessage() {
        _ui.value = _ui.value.copy(message = null)
    }

    /** Warnings the user cleared. One shows again if its condition goes away and comes back (or its text changes). */
    private val _dismissed = MutableStateFlow<Set<String>>(emptySet())
    val dismissed: StateFlow<Set<String>> = _dismissed

    fun clearWarnings(current: List<String>) {
        _dismissed.value = _dismissed.value + current
        clearMessage()
    }

    /** Forget cleared warnings that are no longer active. */
    fun pruneDismissed(active: List<String>) {
        val keep = _dismissed.value.intersect(active.toSet())
        if (keep.size != _dismissed.value.size) _dismissed.value = keep
    }
}
