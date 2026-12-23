package com.example.vfdcontrol
// Drive choice and first-run setup: see DriveFileScreen.kt (controller API /api/drives, /api/setup).

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL

/** The controller refused the request. [setupRequired]: it has no API token yet (first-run setup). */
class ApiException(message: String, val setupRequired: Boolean = false) : IOException(message)

/** Thin REST client for the ESP32 controller (esp32-firmware/vfd_controller). */
class VfdApi(private val host: String, private val port: Int, private val token: String) {

    private suspend fun call(method: String, path: String, body: JSONObject? = null, raw: String? = null): JSONObject =
        withContext(Dispatchers.IO) {
            val conn = URL("http://$host:$port$path").openConnection() as HttpURLConnection
            try {
                conn.requestMethod = method
                // Heartbeats get short timeouts: a stuck one is dropped and the next sent 0.5 s later,
                // instead of waiting out 3.5 s while the controller's heartbeat timeout runs out.
                val hb = path == "/api/heartbeat"
                conn.connectTimeout = if (hb) 800 else 1500
                conn.readTimeout = if (hb) 800
                    else if (path.startsWith("/api/params") || path.startsWith("/api/wifi/scan")) 15000
                    else if (path.startsWith("/api/wifi")) 5000 else 2000
                conn.setRequestProperty("Authorization", "Bearer $token")
                val payload = raw ?: body?.toString()
                if (payload != null) {
                    conn.doOutput = true
                    conn.setRequestProperty("Content-Type", "application/json")
                    conn.outputStream.use { it.write(payload.toByteArray()) }
                }
                val code = conn.responseCode
                val stream = if (code in 200..299) conn.inputStream else conn.errorStream
                val text = stream?.bufferedReader()?.use { it.readText() } ?: "{}"
                val json = runCatching { JSONObject(text) }.getOrDefault(JSONObject())
                if (code !in 200..299)
                    throw ApiException(json.optString("error", "HTTP $code"), json.optBoolean("setup_required"))
                json
            } finally {
                conn.disconnect()
            }
        }

    suspend fun status() = call("GET", "/api/status")
    suspend fun meta() = call("GET", "/api/meta")
    /** The drive definition file the controller was built with (drives/<id>.json). */
    suspend fun drive() = call("GET", "/api/drive")
    suspend fun heartbeat() = call("POST", "/api/heartbeat")
    suspend fun command(cmd: String) = call("POST", "/api/command", JSONObject().put("command", cmd))
    suspend fun setFrequencyHz(hz: Double) = call("POST", "/api/frequency", JSONObject().put("hz", hz))
    suspend fun setDigitalOutput(name: String, on: Boolean) =
        call("POST", "/api/outputs/digital", JSONObject().put("output", name).put("on", on))
    suspend fun setAnalogOutput(channel: String, percent: Double) =
        call("POST", "/api/outputs/analog", JSONObject().put("channel", channel).put("percent", percent))
    suspend fun readParam(code: String) = call("GET", "/api/param/$code").getInt("value")
    suspend fun writeParam(code: String, value: Int, persist: Boolean) =
        call("PUT", "/api/param/$code", JSONObject().put("value", value).put("persist", persist))
    /** Settings the controller keeps for the app, e.g. the last frequency ("last_hz"). */
    suspend fun settings() = call("GET", "/api/settings")

    /** Speed display: motor nameplate rpm at Hz, and spindle rpm at that Hz (dial reading; 0 = off). */
    suspend fun setRpm(motorRpm: Double, motorHz: Double, spindleRpm: Double, note: String) =
        call("PUT", "/api/settings", JSONObject().put("motor_rpm", motorRpm).put("motor_hz", motorHz)
            .put("spindle_rpm", spindleRpm).put("spindle_note", note))

    /** How long the app may go quiet before the controller stops a running motor (1 to 10 s). */
    suspend fun setHeartbeatTimeout(seconds: Double) =
        call("PUT", "/api/settings", JSONObject().put("heartbeat_timeout_s", seconds))

    /** Controller log lines numbered [since] and later. */
    suspend fun log(since: Long) = call("GET", "/api/log?since=$since")

    /** Read several parameters in one request. Returns values and per-code errors. */
    suspend fun readParams(codes: List<String>): JSONObject =
        call("POST", "/api/params/read", JSONObject().put("codes", JSONArray(codes)))

    /** The controller's WiFi settings and state. */
    suspend fun wifi() = call("GET", "/api/wifi")

    /** Nearby networks: {"networks":[{"ssid","rssi_dbm","secure"}]}. Takes a few seconds. */
    suspend fun wifiScan() = call("GET", "/api/wifi/scan")

    /** Save WiFi settings ("hotspot", "client" or "both"); the controller restarts about 2 s after replying. Null fields keep the saved values. */
    suspend fun setWifi(mode: String, ssid: String?, password: String?, hotspotIp: String? = null,
                        hotspotPassword: String? = null): JSONObject {
        val b = JSONObject().put("mode", mode)
        if (!hotspotPassword.isNullOrEmpty()) b.put("hotspot_password", hotspotPassword)
        if (ssid != null) b.put("ssid", ssid)
        if (password != null) b.put("password", password)
        if (hotspotIp != null) b.put("hotspot_ip", hotspotIp)
        return call("PUT", "/api/wifi", b)
    }

    /** First-run state (no token needed): {"setup_required", "hotspot_ssid", "hotspot_password_is_default", "drive"}. */
    suspend fun setupStatus() = call("GET", "/api/setup")

    /** First-run setup: choose the API token, and optionally a new hotspot password. */
    suspend fun setup(token: String, hotspotPassword: String?): JSONObject {
        val b = JSONObject().put("token", token)
        if (!hotspotPassword.isNullOrEmpty()) b.put("hotspot_password", hotspotPassword)
        return call("POST", "/api/setup", b)
    }

    /** Change the controller's API token (needs the current one). */
    suspend fun changeToken(newToken: String) = call("PUT", "/api/auth", JSONObject().put("token", newToken))

    /** Drives the controller can run: {"selected", "active", "drives":[{"id","name","source"}], ...}. */
    suspend fun drives() = call("GET", "/api/drives")

    /** Choose the drive (address 0 = the drive file's); the controller restarts about 2 s after replying. */
    suspend fun selectDrive(id: String, address: Int) =
        call("PUT", "/api/drive/select", JSONObject().put("id", id).put("address", address))

    /** Upload a drive file (its JSON text). */
    suspend fun uploadDrive(text: String) = call("POST", "/api/drive/upload", raw = text)

    suspend fun deleteDrive(id: String) = call("DELETE", "/api/drive/$id")

    suspend fun unlock(password: Int) = call("POST", "/api/unlock", JSONObject().put("password", password))
    suspend fun init(action: String) = call("POST", "/api/init", JSONObject().put("action", action))
}
