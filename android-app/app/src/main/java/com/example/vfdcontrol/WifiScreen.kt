package com.example.vfdcontrol

import android.content.Context
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.launch
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONObject
import kotlin.coroutines.resume

/** The controller's mDNS name (HOSTNAME in config.h); it advertises its web server as an _http._tcp service. */
const val CONTROLLER_MDNS_NAME = "vfd"

/**
 * Look for the controller on the WiFi network the tablet is on (mDNS / DNS-SD) and return its
 * IP address, or null if it isn't found within [timeoutMs].
 */
suspend fun discoverController(context: Context, timeoutMs: Long = 8000): String? = withTimeoutOrNull(timeoutMs) {
    suspendCancellableCoroutine { cont ->
        val nsd = context.getSystemService(Context.NSD_SERVICE) as NsdManager
        var listener: NsdManager.DiscoveryListener? = null
        var done = false
        fun finish(addr: String?) {
            if (done) return
            done = true
            runCatching { listener?.let { nsd.stopServiceDiscovery(it) } }
            if (cont.isActive) cont.resume(addr)
        }
        listener = object : NsdManager.DiscoveryListener {
            override fun onDiscoveryStarted(serviceType: String) {}
            override fun onDiscoveryStopped(serviceType: String) {}
            override fun onStartDiscoveryFailed(serviceType: String, errorCode: Int) { finish(null) }
            override fun onStopDiscoveryFailed(serviceType: String, errorCode: Int) {}
            override fun onServiceLost(service: NsdServiceInfo) {}
            override fun onServiceFound(service: NsdServiceInfo) {
                if (!service.serviceName.startsWith(CONTROLLER_MDNS_NAME, ignoreCase = true)) return
                @Suppress("DEPRECATION")
                nsd.resolveService(service, object : NsdManager.ResolveListener {
                    override fun onResolveFailed(info: NsdServiceInfo, errorCode: Int) {}
                    override fun onServiceResolved(info: NsdServiceInfo) {
                        @Suppress("DEPRECATION")
                        finish(info.host?.hostAddress)
                    }
                })
            }
        }
        cont.invokeOnCancellation { finish(null) }
        runCatching { nsd.discoverServices("_http._tcp", NsdManager.PROTOCOL_DNS_SD, listener) }
            .onFailure { finish(null) }
    }
}

/**
 * Controller WiFi: switch between its own hotspot and joining a network. Saving restarts the
 * controller's WiFi, so every device loses its connection for a moment.
 */
@Composable
fun WifiScreen(vm: VfdViewModel, ui: UiState) {
    val scope = rememberCoroutineScope()
    val settings by vm.settings.collectAsState()
    var info by remember { mutableStateOf<JSONObject?>(null) }
    var mode by remember { mutableStateOf("hotspot") }
    var ssid by remember { mutableStateOf("") }
    var password by remember { mutableStateOf("") }
    var apIp by remember { mutableStateOf("") }
    var apPass by remember { mutableStateOf("") }
    var networks by remember { mutableStateOf<List<JSONObject>>(emptyList()) }
    var busy by remember { mutableStateOf<String?>(null) }
    var msg by remember { mutableStateOf<String?>(null) }
    var msgBad by remember { mutableStateOf(false) }
    var confirm by remember { mutableStateOf(false) }
    var savedMode by remember { mutableStateOf<String?>(null) }
    // The form is filled from the controller once. Later reloads (e.g. after a scan, which briefly drops the
    // hotspot so the app reconnects) only refresh the status rows and must not undo what the user picked.
    var formLoaded by remember { mutableStateOf(false) }
    var showPassword by remember { mutableStateOf(false) }

    // While this page is open, refresh the status every 3 s, so you can watch the controller join the
    // network (useful without the OLED). Only the status rows change, never the form.
    val reachableNow by rememberUpdatedState(ui.reachable)
    LaunchedEffect(Unit) {
        while (true) {
            kotlinx.coroutines.delay(3000)
            if (reachableNow && busy == null && formLoaded) runCatching { vm.wifi() }.onSuccess { info = it }
        }
    }

    fun say(text: String?, bad: Boolean = false) { msg = text; msgBad = bad }

    LaunchedEffect(ui.reachable) {
        if (!ui.reachable) return@LaunchedEffect
        // Retry: just after a scan or a WiFi change the controller can be busy for a few seconds.
        var result = runCatching { vm.wifi() }
        repeat(3) {
            if (result.isSuccess) return@repeat
            kotlinx.coroutines.delay(1500)
            result = runCatching { vm.wifi() }
        }
        result.onSuccess { w ->
            info = w
            if (!formLoaded) {
                formLoaded = true
                mode = w.optString("mode", "hotspot")
                if (ssid.isEmpty()) ssid = w.optString("ssid")
                if (apIp.isEmpty()) apIp = w.optString("hotspot_ip_setting", DEFAULT_HOTSPOT_IP).ifEmpty { DEFAULT_HOTSPOT_IP }
            }
            if (msgBad && msg?.startsWith("Couldn't read the WiFi settings") == true) say(null)
        }.onFailure { if (info == null) say("Couldn't read the WiFi settings: ${it.message}", true) }
    }

    Text("Controller WiFi", fontWeight = FontWeight.Bold)
    val w = info
    if (w == null) {
        Text(if (ui.reachable) "Reading…" else "Not connected to the controller.", color = Color.Gray)
    } else {
        val rows = mutableListOf(
            "Saved mode" to when (w.optString("mode")) {
                "client" -> "Join ${w.optString("ssid")}"
                "both" -> "Hotspot + ${w.optString("ssid")}"
                else -> "Hotspot"
            },
            "Hotspot" to (if (w.optBoolean("hotspot_active")) "${w.optString("hotspot_ssid")} at ${w.optString("hotspot_ip")}" else "off"),
            "Network" to (if (w.optBoolean("connected")) "${w.optString("ip")} (${w.optInt("rssi_dbm")} dBm)" else "not joined"),
            "Name on the network" to "${w.optString("hostname")}:${w.optInt("port", 8080)}",
        )
        if (w.optBoolean("fallback")) rows += "Note" to "Couldn't join ${w.optString("ssid")}, so the hotspot is on"
        rows.forEach { (k, v) ->
            Row(Modifier.fillMaxWidth().padding(vertical = 2.dp)) {
                Text(k, color = Color.Gray, modifier = Modifier.weight(1f))
                Text(v)
            }
        }
        // Joined a network: say so plainly and offer to use that address from now on.
        val netIp = w.optString("ip")
        if (w.optBoolean("connected") && netIp.isNotEmpty()) {
            Text("Joined ${w.optString("ssid")}: the controller is at $netIp (also ${w.optString("hostname")}).",
                color = Color(0xFF66BB6A), fontSize = 14.sp)
            if (settings.host != netIp)
                OutlinedButton(onClick = { vm.saveSettings(settings.copy(host = netIp)) }) {
                    Text("Use $netIp in the app")
                }
        } else if (w.optString("mode") != "hotspot") {
            Text("Not joined to ${w.optString("ssid")} yet (this page updates every few seconds).",
                color = Color.Gray, fontSize = 14.sp)
        }
    }

    Spacer(Modifier.height(16.dp))
    Text("Mode", fontWeight = FontWeight.Bold)
    listOf("hotspot" to "Hotspot – tablets join VFD-Control",
        "client" to "Join a WiFi network",
        "both" to "Both – hotspot and your network at the same time").forEach { (value, label) ->
        Row(Modifier.fillMaxWidth().clickable { mode = value }.padding(vertical = 2.dp),
            verticalAlignment = Alignment.CenterVertically) {
            RadioButton(selected = mode == value, onClick = { mode = value })
            Text(label)
        }
    }

    if (mode != "client") {
        OutlinedTextField(apIp, { apIp = it.trim() }, singleLine = true, label = { Text("Hotspot address") },
            supportingText = { Text("Outside your network's range: if it is 192.168.4.x, don't use 192.168.4.1. Default $DEFAULT_HOTSPOT_IP.") },
            modifier = Modifier.fillMaxWidth())
        OutlinedTextField(apPass, { apPass = it }, singleLine = true, label = { Text("Hotspot password") },
            placeholder = { Text("Leave empty to keep the current one") },
            supportingText = { Text(if (w?.optBoolean("hotspot_password_is_default") == true)
                "Still the starting password every new controller has: set your own (8-63 characters)." else "8-63 characters.") },
            modifier = Modifier.fillMaxWidth())
    }
    if (mode != "hotspot") {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            OutlinedTextField(ssid, { ssid = it }, label = { Text("Network name (SSID)") }, singleLine = true,
                modifier = Modifier.weight(1f))
            OutlinedButton(enabled = busy == null && ui.reachable, onClick = {
                busy = "scan"; say("Scanning (a few seconds)…")
                scope.launch {
                    runCatching { vm.scanWifi() }
                        .onSuccess { networks = it; say(if (it.isEmpty()) "No networks found" else "Tap a network to use it") }
                        .onFailure { say("Scan failed: ${it.message}", true) }
                    busy = null
                }
            }) { Text("Scan") }
        }
        networks.forEach { n ->
            Row(Modifier.fillMaxWidth().clickable { ssid = n.optString("ssid") }.padding(vertical = 6.dp, horizontal = 4.dp)) {
                Text(n.optString("ssid"), modifier = Modifier.weight(1f),
                    fontWeight = if (n.optString("ssid") == ssid) FontWeight.Bold else FontWeight.Normal)
                Text("${n.optInt("rssi_dbm")} dBm" + if (n.optBoolean("secure", true)) "" else "  open",
                    color = Color.Gray, fontSize = 13.sp)
            }
        }
        OutlinedTextField(password, { password = it }, singleLine = true,
            label = { Text("Password") },
            placeholder = { Text(if (w?.optBoolean("has_password") == true) "Leave empty to keep the saved one" else "Empty = open network") },
            visualTransformation = if (showPassword) VisualTransformation.None else PasswordVisualTransformation(),
            trailingIcon = { TextButton(onClick = { showPassword = !showPassword }) { Text(if (showPassword) "Hide" else "Show") } },
            modifier = Modifier.fillMaxWidth())
    }

    Spacer(Modifier.height(8.dp))
    Button(enabled = busy == null && ui.reachable, onClick = {
        if (mode != "hotspot" && ssid.isBlank()) say("Enter the network name", true)
        else if (mode != "client" && !Regex("""\d{1,3}(\.\d{1,3}){3}""").matches(apIp)) say("Enter the hotspot address, e.g. $DEFAULT_HOTSPOT_IP", true)
        else if (mode != "client" && apPass.isNotEmpty() && apPass.length !in 8..63) say("The hotspot password must be 8-63 characters", true)
        else confirm = true
    }) { Text("Save and restart WiFi") }

    msg?.let { Text(it, color = if (msgBad) Color(0xFFFF8A80) else Color.Gray) }

    // After a change: point the app at the controller's new address.
    if (savedMode != null) {
        Spacer(Modifier.height(8.dp))
        if (savedMode != "client") {
            Text("On the VFD-Control hotspot, use:", fontSize = 13.sp, color = Color.Gray)
            OutlinedButton(onClick = {
                vm.saveSettings(settings.copy(host = apIp))
                say("App now uses $apIp")
            }) { Text("Use $apIp") }
        }
        if (savedMode != "hotspot") {
            Text("On $ssid (wait for the controller to restart):", fontSize = 13.sp, color = Color.Gray)
            FindControllerButton(vm) { say(it.first, it.second) }
        }
        ConnectCheckText(vm)
    }

    Spacer(Modifier.height(12.dp))
    Text("Both: the hotspot stays up while the controller is also on your network (one radio, so the hotspot follows the " +
        "network's channel and hotspot devices may reconnect briefly when it joins). " +
        "Changing WiFi restarts the controller's WiFi and drops every connection, so it is refused while the motor runs. " +
        "In client mode, if the controller can't join the network within 20 s it starts its hotspot as well, so you can fix the " +
        "settings from there. Holding the board's BOOT button for 5 s, then letting go, also switches it back to the hotspot.",
        fontSize = 12.sp, color = Color.Gray)

    if (confirm) {
        val where = when (mode) {
            "client" -> "join $ssid"
            "both" -> "start its hotspot at $apIp and join $ssid"
            else -> "start its own VFD-Control hotspot at $apIp"
        }
        AlertDialog(onDismissRequest = { confirm = false },
            title = { Text("Restart controller WiFi?") },
            text = { Text("The controller will restart and $where. This app will lose its connection until the tablet is on the same network.") },
            confirmButton = {
                TextButton(onClick = {
                    confirm = false
                    busy = "save"
                    scope.launch {
                        runCatching { vm.setWifi(mode, ssid.trim(), password.ifEmpty { null }, apIp.trim(), apPass.ifEmpty { null }) }
                            .onSuccess { r -> say(r.optString("message", "Saved")); savedMode = mode; password = ""; apPass = "" }
                            .onFailure { say(it.message ?: "Failed", true) }
                        busy = null
                    }
                }) { Text("Restart WiFi") }
            },
            dismissButton = { TextButton(onClick = { confirm = false }) { Text("Cancel") } })
    }
}

/** Searches the tablet's current WiFi network for the controller and, if found, connects the app to it. */
@Composable
fun FindControllerButton(vm: VfdViewModel, onResult: (Pair<String, Boolean>) -> Unit) {
    val scope = rememberCoroutineScope()
    val context = LocalContext.current
    val settings by vm.settings.collectAsState()
    var searching by remember { mutableStateOf(false) }
    OutlinedButton(enabled = !searching, onClick = {
        searching = true
        onResult("Searching this WiFi network for the controller…" to false)
        scope.launch {
            val ip = discoverController(context)
            searching = false
            if (ip != null) {
                vm.saveSettings(settings.copy(host = ip))
                onResult("Found the controller at $ip; the app now uses it." to false)
            } else {
                onResult(("Not found. Check the tablet is on the same network, or type the address shown on the " +
                    "controller's display into Settings.") to true)
            }
        }
    }) { Text(if (searching) "Searching…" else "Find controller on this network") }
}
