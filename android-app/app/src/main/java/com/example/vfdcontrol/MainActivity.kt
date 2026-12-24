package com.example.vfdcontrol

import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.viewModels
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Build
import androidx.compose.material.icons.filled.Edit
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.Info
import androidx.compose.material.icons.filled.List
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material.icons.filled.Share
import androidx.compose.material.icons.filled.Warning
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import org.json.JSONObject

class MainActivity : ComponentActivity() {
    private val vm: VfdViewModel by viewModels()
    private lateinit var connectivity: ConnectivityManager

    // The controller's hotspot has no internet, so Android would normally send
    // traffic over mobile data or another network instead. Binding the app to
    // the WiFi network keeps every request on the hotspot.
    private val wifiCallback = object : ConnectivityManager.NetworkCallback() {
        override fun onAvailable(network: Network) { connectivity.bindProcessToNetwork(network) }
        override fun onLost(network: Network) { connectivity.bindProcessToNetwork(null) }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        connectivity = getSystemService(ConnectivityManager::class.java)
        val request = NetworkRequest.Builder()
            .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
            .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
            .build()
        connectivity.requestNetwork(request, wifiCallback)
        setContent { MaterialTheme(colorScheme = VfdColors) { App(vm) } }
    }

    override fun onDestroy() {
        runCatching { connectivity.unregisterNetworkCallback(wifiCallback) }
        connectivity.bindProcessToNetwork(null)
        super.onDestroy()
    }

    override fun onStart() { super.onStart(); vm.start() }
    override fun onStop() { vm.stop(); super.onStop() }
}

/** Pages behind the gear menu. I/O only appears for drives whose outputs can be switched over Modbus (not the GK3000-2S). */
fun gearPagesFor(ui: UiState): List<String> =
    listOfNotNull("Drive", "Params", if (ui.doBits.isNotEmpty()) "I/O" else null, "Log", "WiFi", "Drive file", "Settings")

/** Highest setpoint the app offers. The controller enforces the same limit (FREQ_LIMIT_HZ). */
const val FREQ_LIMIT_HZ = 60.0

const val SAFETY_NOTE = "The hard-wired E-stop is the primary emergency stop. This app is not a safety device."

/** Warnings shown behind the icon at the bottom of the screen. */
fun warningsFor(ui: UiState): List<String> {
    val st = ui.status
    val w = mutableListOf<String>()
    ui.message?.let { w += it }
    val reason = st.optString("stop_reason")
    if (reason.isNotEmpty()) w += "Motor shut down: $reason"
    else if (st.optBoolean("watchdog_tripped")) w += "The drive was stopped because the app lost contact with the controller."
    if (st.optBoolean("fault_active"))
        w += "Drive fault: ${st.optString("fault_text")}. " + st.optString("fault_hint").ifEmpty { "Fix the cause, then press FAULT RESET." }
    val maxF = st.optDouble("max_frequency", Double.NaN)
    if (!maxF.isNaN() && maxF > 0 && maxF + 0.01 < FREQ_LIMIT_HZ)
        w += "The drive's maximum frequency (%s) is %.2f Hz, so it will not go above that. Set it to 60.00 Hz on the Drive page (gear menu) to use the full range."
            .format(ui.drive?.maxFrequencyParam?.ifEmpty { null } ?: "max frequency", maxF)
    return w
}

@Composable
fun App(vm: VfdViewModel) {
    val ui by vm.ui.collectAsStateWithLifecycle()
    val style by vm.navStyle.collectAsStateWithLifecycle()
    var selected by remember { mutableStateOf("Run") }
    val gearPages = gearPagesFor(ui)
    val page = if (selected == "Run" || selected == "Monitor" || selected in gearPages) selected else "Run"
    var showWarnings by remember { mutableStateOf(false) }
    val active = warningsFor(ui)
    val dismissed by vm.dismissed.collectAsStateWithLifecycle()
    LaunchedEffect(active) { vm.pruneDismissed(active) }
    val warnings = active.filter { it !in dismissed }
    // Pop up once per shutdown the user didn't ask for; it stays in the warnings until the next run.
    val stopReason = ui.status.optString("stop_reason")
    val stopKey = if (stopReason.isEmpty()) "" else "${ui.status.optLong("stop_seq")}:$stopReason"
    var seenStopKey by remember { mutableStateOf("") }
    if (stopKey.isNotEmpty() && stopKey != seenStopKey) {
        val ago = ui.status.optLong("stop_age_s", 0)
        AlertDialog(
            onDismissRequest = { seenStopKey = stopKey },
            title = { Text("Motor shut down") },
            text = { Text(stopReason + if (ago >= 60) "\n\n(${ago / 60} min ago)" else "") },
            confirmButton = { TextButton(onClick = { seenStopKey = stopKey }) { Text("OK") } })
    }
    Scaffold(
        topBar = {
            Column {
                TopBar(page, { selected = it }, style, gearPages, warnings.size) { showWarnings = true }
                StatusStrip(ui)
            }
        }
    ) { pad ->
        if (page == "Log") {
            LogScreen(vm, Modifier.padding(pad).fillMaxSize().padding(horizontal = 24.dp, vertical = 12.dp))
        } else Column(Modifier.padding(pad).fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = 24.dp, vertical = 12.dp)) {
            // A new controller must be set up (token, hotspot password) before anything else; the
            // Settings page stays available in case the app is pointed at the wrong controller.
            if (ui.setupRequired && page != "Settings") FirstRunScreen(vm) else when (page) {
                "Run" -> RunScreen(vm, ui)
                "Monitor" -> MonitorScreen(ui)
                "I/O" -> IoScreen(vm, ui)
                "Drive" -> DriveSettingsScreen(vm, ui)
                "Params" -> ParamScreen(vm, ui)
                "WiFi" -> WifiScreen(vm, ui)
                "Drive file" -> DriveFileScreen(vm, ui)
                "Settings" -> SetupScreen(vm, ui)
            }
        }
    }
    if (showWarnings) {
        AlertDialog(
            onDismissRequest = { showWarnings = false },
            icon = { Icon(Icons.Filled.Warning, contentDescription = null, tint = AMBER_WARN) },
            title = { Text(if (warnings.isEmpty()) "No active warnings" else "Warnings") },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    warnings.forEach { Text("• $it") }
                    if (warnings.isNotEmpty())
                        Text("Clear all hides these until they happen again. A drive fault still needs FAULT RESET.",
                            fontSize = 14.sp, color = TextMuted)
                    HorizontalDivider()
                    Text(SAFETY_NOTE, fontSize = 13.sp, color = TextMuted)
                }
            },
            confirmButton = {
                TextButton(onClick = { vm.clearMessage(); showWarnings = false }) { Text("Close") }
            },
            dismissButton = {
                if (warnings.isNotEmpty()) TextButton(onClick = { vm.clearWarnings(warnings); showWarnings = false }) {
                    Text("Clear all")
                }
            }
        )
    }
}

private val AMBER_WARN = Color(0xFFFFB300)

private fun gearIcon(page: String): ImageVector = when (page) {
    "Drive" -> Icons.Filled.Build
    "Params" -> Icons.Filled.Edit
    "I/O" -> Icons.Filled.Share
    "Log" -> Icons.Filled.List
    "WiFi" -> Icons.Filled.Home
    "Drive file" -> Icons.Filled.Info
    else -> Icons.Filled.Settings
}

/**
 * Top bar: Run and Monitor on the left; on the right the warning triangle (with the count inside it)
 * and the gear, which opens a menu of the settings pages.
 */
@Composable
fun TopBar(page: String, onPage: (String) -> Unit, style: NavStyle, gearPages: List<String>, warningCount: Int,
           onWarnings: () -> Unit) {
    var menu by remember { mutableStateOf(false) }
    Surface(tonalElevation = 3.dp) {
        Row(Modifier.fillMaxWidth().statusBarsPadding().heightIn(min = 60.dp).padding(horizontal = 8.dp, vertical = 4.dp),
            verticalAlignment = Alignment.CenterVertically) {
            NavButton("Run", Icons.Filled.PlayArrow, page == "Run", style) { onPage("Run") }
            Spacer(Modifier.width(4.dp))
            NavButton("Monitor", AppIcons.Speed, page == "Monitor", style) { onPage("Monitor") }
            Spacer(Modifier.weight(1f))
            if (page in gearPages) {
                Text(if (page == "Drive") "Drive settings" else page, fontWeight = FontWeight.Bold, fontSize = 16.sp)
                Spacer(Modifier.width(12.dp))
            }
            IconButton(onClick = onWarnings) {
                Box(contentAlignment = Alignment.Center) {
                    Icon(AppIcons.Triangle,
                        contentDescription = if (warningCount == 0) "No warnings" else "$warningCount warnings",
                        tint = if (warningCount > 0) AMBER_WARN else TextMuted, modifier = Modifier.size(32.dp))
                    if (warningCount > 0)
                        Text(if (warningCount > 9) "9+" else "$warningCount", color = Color.Black,
                            fontSize = 14.sp, fontWeight = FontWeight.Bold, modifier = Modifier.padding(top = 9.dp))
                }
            }
            Box {
                IconButton(onClick = { menu = true }) {
                    Icon(Icons.Filled.Settings, contentDescription = "Settings menu", modifier = Modifier.size(28.dp),
                        tint = if (page in gearPages) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurfaceVariant)
                }
                DropdownMenu(expanded = menu, onDismissRequest = { menu = false }) {
                    gearPages.forEach { p ->
                        DropdownMenuItem(
                            text = { Text(if (p == "Drive") "Drive settings" else p) },
                            leadingIcon = { Icon(gearIcon(p), contentDescription = null) },
                            onClick = { menu = false; onPage(p) })
                    }
                }
            }
        }
    }
}

/** Run / Monitor button drawn as an icon, text, or icon with the text below it. */
@Composable
fun NavButton(label: String, icon: ImageVector, selected: Boolean, style: NavStyle, onClick: () -> Unit) {
    val cs = MaterialTheme.colorScheme
    val fg = if (selected) cs.onSecondaryContainer else cs.onSurfaceVariant
    Box(Modifier.clip(RoundedCornerShape(14.dp))
        .background(if (selected) cs.secondaryContainer else Color.Transparent)
        .clickable(onClick = onClick)
        .heightIn(min = 48.dp)
        .padding(horizontal = 18.dp, vertical = 4.dp),
        contentAlignment = Alignment.Center) {
        when (style) {
            NavStyle.ICONS -> Icon(icon, contentDescription = label, tint = fg, modifier = Modifier.size(30.dp))
            NavStyle.TEXT -> Text(label, color = fg, fontSize = 17.sp, fontWeight = if (selected) FontWeight.Bold else FontWeight.Normal)
            NavStyle.BOTH -> Column(horizontalAlignment = Alignment.CenterHorizontally) {
                Icon(icon, contentDescription = null, tint = fg, modifier = Modifier.size(26.dp))
                Text(label, color = fg, fontSize = 14.sp, fontWeight = if (selected) FontWeight.Bold else FontWeight.Normal)
            }
        }
    }
}

/** "RUNNING FORWARD", or "JOGGING FORWARD" while a jog button is held. */
fun runText(st: JSONObject): String {
    val run = st.optString("run_status")
    val dir = when (run) { "running_forward" -> " FORWARD"; "running_reverse" -> " REVERSE"; else -> "" }
    return (if (st.optBoolean("jogging")) "JOGGING" else "RUNNING") + dir
}

/** Drive state strip under the top bar. Hidden while the app has no contact with the controller. */
@Composable
fun StatusStrip(ui: UiState) {
    if (!ui.reachable) return
    val st = ui.status
    val (txt, col) = when {
        !ui.connected -> "Drive offline: ${st.optString("error")}" to Color(0xFFB71C1C)
        st.optBoolean("fault_active") -> "FAULT: ${st.optString("fault_text")}" to Color(0xFFB71C1C)
        st.optBoolean("watchdog_tripped") -> "Stopped by watchdog (link lost)" to Color(0xFFE65100)
        st.optString("run_status").startsWith("running") -> runText(st) to Color(0xFF2E7D32)
        else -> "STOPPED" to Color(0xFF37474F)
    }
    // Under a fault: what usually causes it and how to clear it, from the drive file's fault.hints.
    val hint = if (ui.connected && st.optBoolean("fault_active")) st.optString("fault_hint").ifEmpty { null } else null
    Column(Modifier.fillMaxWidth().background(col).padding(horizontal = 16.dp, vertical = 8.dp)) {
        Text(txt, color = Color.White, fontWeight = FontWeight.Bold)
        if (hint != null) Text(hint, color = Color.White, fontSize = 14.sp)
    }
}

@Composable
fun RunScreen(vm: VfdViewModel, ui: UiState) {
    val st = ui.status
    var target by remember { mutableDoubleStateOf(0.0) }
    var entering by remember { mutableStateOf(false) }
    var editingRpm by remember { mutableStateOf(false) }
    val rpm = RpmSettings.from(st)
    // Each time the app (re)connects, start from the last frequency saved on the controller.
    LaunchedEffect(ui.settingsEpoch) {
        val saved = ui.lastHz ?: st.optDouble("last_hz", Double.NaN).takeIf { !it.isNaN() }
        if (ui.settingsEpoch > 0 && saved != null) target = (Math.round(saved * 10) / 10.0).coerceIn(0.0, FREQ_LIMIT_HZ)
    }
    fun nudge(step: Double) { target = (Math.round((target + step) * 10) / 10.0).coerceIn(0.0, FREQ_LIMIT_HZ) }
    fun send() = vm.setFrequency(target)

    BoxWithConstraints(Modifier.fillMaxWidth()) {
        val wide = maxWidth >= 720.dp
        val readouts: @Composable () -> Unit = {
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceEvenly) {
                Readout("Output", "%.2f Hz".format(st.optDouble("output_frequency", 0.0)))
                Readout("Current", "%.2f A".format(st.optDouble("output_current", 0.0)))
                Readout("Motor", st.optLong("motor_rpm", -1).takeIf { it >= 0 }?.let { "$it rpm" }
                    ?: "${st.optInt("running_speed", 0)} rpm")
            }
            // Spindle speed (or motor speed until a dial reading is entered); tap to change.
            Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(10.dp)).clickable { editingRpm = true }.padding(vertical = 4.dp),
                horizontalAlignment = Alignment.CenterHorizontally) {
                val spindle = rpm.spindleRpm > 0
                val value = if (!ui.connected) "—" else if (spindle) st.optLong("spindle_rpm", 0).toString()
                    else st.optLong("motor_rpm", 0).toString()
                Row(verticalAlignment = Alignment.Bottom) {
                    Text(value, fontSize = 40.sp, fontWeight = FontWeight.Bold)
                    Text(if (spindle) "  rpm spindle" else "  rpm motor", fontSize = 22.sp, fontWeight = FontWeight.SemiBold,
                        modifier = Modifier.padding(bottom = 6.dp))
                }
                Text(if (spindle) "Dial %.0f rpm at %.0f Hz%s — tap to change".format(rpm.spindleRpm, rpm.motorHz,
                        if (rpm.note.isNotEmpty()) " (${rpm.note})" else "")
                    else "Tap to enter the speed dial reading for spindle rpm", fontSize = 15.sp)
            }
        }
        val setpoint: @Composable () -> Unit = {
            Column(horizontalAlignment = Alignment.CenterHorizontally, modifier = Modifier.fillMaxWidth()) {
                Text("Setpoint (0 – %.0f Hz)".format(FREQ_LIMIT_HZ), fontSize = 16.sp, fontWeight = FontWeight.SemiBold)
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    ArrowButton("▼▼", "−1", onStep = { nudge(-1.0) }, onDone = ::send)
                    ArrowButton("▼", "−0.1", onStep = { nudge(-0.1) }, onDone = ::send)
                    Text("%.1f Hz".format(target), fontSize = 32.sp, fontWeight = FontWeight.Bold,
                        modifier = Modifier.widthIn(min = 130.dp)
                            .clip(RoundedCornerShape(10.dp))
                            .clickable { entering = true }
                            .border(2.dp, Color(0xFFB0BEC5), RoundedCornerShape(10.dp))
                            .padding(vertical = 6.dp),
                        textAlign = androidx.compose.ui.text.style.TextAlign.Center)
                    ArrowButton("▲", "+0.1", onStep = { nudge(0.1) }, onDone = ::send)
                    ArrowButton("▲▲", "+1", onStep = { nudge(1.0) }, onDone = ::send)
                }
                if (target > 0) {
                    val m = Math.round(target * rpm.motorRpm / rpm.motorHz)
                    Text((if (rpm.spindleRpm > 0) "≈ ${Math.round(target * rpm.spindleRpm / rpm.motorHz)} rpm spindle, " else "≈ ") +
                        "$m rpm motor", fontSize = 15.sp)
                }
                Text("Tap an arrow to step, hold to keep changing; the speed is sent when you let go. " +
                    "Tap the number to type a speed.", fontSize = 15.sp)
                ui.lastHz?.let { Text("Saved on the controller: %.1f Hz".format(it), fontSize = 15.sp) }
                ownerText(ui.status)?.let { Text(it, fontSize = 13.sp, color = Color(0xFFFFB300)) }
            }
        }
        val controls: @Composable () -> Unit = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    RunButton("FORWARD", Color(0xFF2E7D32), Modifier.weight(1f)) { vm.command("forward") }
                    RunButton("REVERSE", Color(0xFF1565C0), Modifier.weight(1f)) { vm.command("reverse") }
                }
                RunButton("STOP", Color(0xFFC62828), Modifier.fillMaxWidth(), height = 64.dp) { vm.command("stop") }
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    RunButton("COAST STOP", Color(0xFF6A1B9A), Modifier.weight(1f)) { vm.command("coast_stop") }
                    RunButton("FAULT RESET", Color(0xFFEF6C00), Modifier.weight(1f)) { vm.command("fault_reset") }
                }
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    HoldButton("◀ JOG REV (hold)", Modifier.weight(1f), onPress = { vm.command("jog_reverse") }, onRelease = { vm.command("stop") })
                    HoldButton("JOG FWD (hold) ▶", Modifier.weight(1f), onPress = { vm.command("jog_forward") }, onRelease = { vm.command("stop") })
                }
            }
        }
        if (editingRpm) SpindleSpeedDialog(vm, rpm) { editingRpm = false }
        if (entering) {
            FrequencyEntryDialog(target, onDismiss = { entering = false }) { hz ->
                target = hz
                entering = false
                send()
            }
        }
        if (wide) {
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(32.dp)) {
                Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(24.dp)) { readouts(); setpoint() }
                Box(Modifier.weight(1f)) { controls() }
            }
        } else {
            Column(verticalArrangement = Arrangement.spacedBy(16.dp)) { readouts(); setpoint(); controls() }
        }
    }
}

/** Speed display settings, kept on the controller (status "rpm"). */
data class RpmSettings(val motorRpm: Double, val motorHz: Double, val spindleRpm: Double, val note: String) {
    companion object {
        fun from(st: org.json.JSONObject): RpmSettings {
            val r = st.optJSONObject("rpm")
            val mr = r?.optDouble("motor_rpm", 1710.0) ?: 1710.0
            val mh = r?.optDouble("motor_hz", 60.0) ?: 60.0
            return RpmSettings(if (mr > 0) mr else 1710.0, if (mh > 0) mh else 60.0,
                r?.optDouble("spindle_rpm", 0.0) ?: 0.0, r?.optString("spindle_note", "") ?: "")
        }
    }
}

/** Enter the Varispeed dial reading (spindle rpm at the motor's nameplate Hz) and the motor nameplate. */
@Composable
fun SpindleSpeedDialog(vm: VfdViewModel, cur: RpmSettings, onDismiss: () -> Unit) {
    fun f(v: Double) = if (v == Math.floor(v)) "%.0f".format(v) else v.toString()
    var dial by remember { mutableStateOf(if (cur.spindleRpm > 0) f(cur.spindleRpm) else "") }
    var note by remember { mutableStateOf(cur.note) }
    var mr by remember { mutableStateOf(f(cur.motorRpm)) }
    var mh by remember { mutableStateOf(f(cur.motorHz)) }
    var error by remember { mutableStateOf<String?>(null) }
    var saving by remember { mutableStateOf(false) }
    fun num(s: String) = s.trim().replace(',', '.').toDoubleOrNull()
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text("Spindle speed") },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("Enter the spindle speed the head gives with the motor at ${f(num(mh) ?: cur.motorHz)} Hz: the Varispeed " +
                    "dial reading (high or low range scale), or the speed chart's figure for the belt position. The spindle " +
                    "speed shown is that × output Hz ÷ ${f(num(mh) ?: cur.motorHz)}. Change it whenever you move the dial, " +
                    "the belt or the range.", fontSize = 13.sp, color = TextMuted)
                OutlinedTextField(dial, { dial = it }, label = { Text("Spindle rpm at ${f(num(mh) ?: cur.motorHz)} Hz (empty = off)") },
                    singleLine = true, keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal))
                OutlinedTextField(note, { if (it.length <= 40) note = it }, label = { Text("Note, e.g. high range (optional)") }, singleLine = true)
                Text("Motor nameplate", fontSize = 13.sp, color = TextMuted)
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    OutlinedTextField(mr, { mr = it }, label = { Text("rpm") }, singleLine = true, modifier = Modifier.weight(1f),
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal))
                    OutlinedTextField(mh, { mh = it }, label = { Text("at Hz") }, singleLine = true, modifier = Modifier.weight(1f),
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal))
                }
                error?.let { Text(it, color = Color(0xFFFF8A80), fontSize = 13.sp) }
            }
        },
        confirmButton = {
            TextButton(enabled = !saving, onClick = {
                val d = if (dial.isBlank()) 0.0 else num(dial)
                val r = num(mr); val h = num(mh)
                if (d == null || r == null || h == null) { error = "Numbers only"; return@TextButton }
                saving = true
                vm.setRpm(r, h, d, note.trim()) { e -> saving = false; if (e == null) onDismiss() else error = e }
            }) { Text("Save") }
        },
        dismissButton = { TextButton(onClick = onDismiss) { Text("Cancel") } },
    )
}

/** Type a frequency instead of using the arrows. */
@Composable
fun FrequencyEntryDialog(current: Double, onDismiss: () -> Unit, onSet: (Double) -> Unit) {
    var text by remember { mutableStateOf("%.1f".format(current)) }
    var error by remember { mutableStateOf<String?>(null) }
    fun submit() {
        val v = text.trim().replace(',', '.').toDoubleOrNull()
        error = when {
            v == null -> "Enter a number"
            v < 0 || v > FREQ_LIMIT_HZ -> "Enter 0 to %.0f Hz".format(FREQ_LIMIT_HZ)
            else -> null
        }
        if (error == null && v != null) onSet(Math.round(v * 10) / 10.0)
    }
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text("Set frequency") },
        text = {
            OutlinedTextField(text, { text = it; error = null }, singleLine = true,
                label = { Text("Hz (0 – %.0f)".format(FREQ_LIMIT_HZ)) },
                isError = error != null,
                supportingText = { Text(error ?: "Sent to the drive when you press Set") },
                keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal, imeAction = ImeAction.Done),
                keyboardActions = KeyboardActions(onDone = { submit() }),
                modifier = Modifier.fillMaxWidth())
        },
        confirmButton = { TextButton(onClick = { submit() }) { Text("Set") } },
        dismissButton = { TextButton(onClick = onDismiss) { Text("Cancel") } },
    )
}

@Composable
fun Readout(label: String, value: String) {
    Column(horizontalAlignment = Alignment.CenterHorizontally) {
        Text(label, fontSize = 16.sp)
        Text(value, fontSize = 24.sp, fontWeight = FontWeight.Bold)
    }
}

@Composable
fun RunButton(text: String, color: Color, modifier: Modifier = Modifier, height: androidx.compose.ui.unit.Dp = 48.dp, onClick: () -> Unit) {
    Button(onClick = onClick, modifier = modifier.height(height),
        // White labels on every coloured button: the theme's onPrimary is a dark blue that disappears on them.
        colors = ButtonDefaults.buttonColors(containerColor = color, contentColor = Color.White),
        shape = RoundedCornerShape(10.dp), contentPadding = PaddingValues(horizontal = 8.dp)) {
        Text(text, fontWeight = FontWeight.Bold, fontSize = 16.sp)
    }
}

/** Arrow key: one step on tap; repeats while held (faster the longer it is held). onDone fires on release. */
@Composable
fun ArrowButton(glyph: String, caption: String, onStep: () -> Unit, onDone: () -> Unit) {
    val scope = rememberCoroutineScope()
    var down by remember { mutableStateOf(false) }
    val step by rememberUpdatedState(onStep)
    val done by rememberUpdatedState(onDone)
    // The step is written large inside the button (light slate with a white edge), so it can be read
    // from an angle; the arrow is above it.
    Column(horizontalAlignment = Alignment.CenterHorizontally) {
        Box(Modifier.size(width = 66.dp, height = 64.dp)
            .background(if (down) Color(0xFF00897B) else Color(0xFF607D8B), RoundedCornerShape(10.dp))
            .border(2.dp, Color.White.copy(alpha = 0.6f), RoundedCornerShape(10.dp))
            .pointerInput(Unit) {
                detectTapGestures(onPress = {
                    down = true
                    step()
                    val repeater = scope.launch {
                        delay(400)
                        var wait = 150L
                        while (true) { step(); delay(wait); if (wait > 50) wait -= 10 }
                    }
                    tryAwaitRelease()
                    repeater.cancel()
                    down = false
                    done()
                })
            }, contentAlignment = Alignment.Center) {
            Column(horizontalAlignment = Alignment.CenterHorizontally) {
                Text(glyph, fontSize = 14.sp, color = Color.White, lineHeight = 14.sp)
                Text(caption, fontSize = 20.sp, fontWeight = FontWeight.Bold, color = Color.White, lineHeight = 22.sp)
            }
        }
    }
}

@Composable
fun HoldButton(text: String, modifier: Modifier, onPress: () -> Unit, onRelease: () -> Unit) {
    var down by remember { mutableStateOf(false) }
    Box(modifier
        .height(48.dp)
        .background(if (down) Color(0xFF00897B) else Color(0xFF455A64), RoundedCornerShape(10.dp))
        .pointerInput(Unit) {
            detectTapGestures(onPress = {
                down = true; onPress()
                tryAwaitRelease()
                down = false; onRelease()
            })
        }, contentAlignment = Alignment.Center) {
        Text(text, fontWeight = FontWeight.Bold, fontSize = 14.sp)
    }
}

/** Drive readings with names and units. Values the controller doesn't send are left out. */
@Composable
fun MonitorScreen(ui: UiState) {
    val st = ui.status
    if (!ui.reachable) {
        Text("No contact with the controller.", color = TextMuted)
        return
    }
    fun num(k: String): Double? = if (st.has(k) && !st.isNull(k)) st.optDouble(k).takeIf { !it.isNaN() } else null
    val running = st.optString("run_status").startsWith("running")
    val drive = ui.drive

    // Headline: what the drive is told vs what it is doing.
    val setHz = num("set_frequency")
        ?: num("comm_setpoint_pct")?.let { pct -> num("max_frequency")?.let { it * pct / 100 } }
    Row(Modifier.fillMaxWidth().padding(vertical = 8.dp), horizontalArrangement = Arrangement.SpaceEvenly) {
        Readout("Set frequency", setHz?.let { "%.2f Hz".format(it) } ?: "—")
        Readout("Output frequency", num("output_frequency")?.let { "%.2f Hz".format(it) } ?: "—")
    }
    if (!running) Text("Output frequency is 0 while the motor is stopped. Press FORWARD or REVERSE on the Run page to run.",
        fontSize = 14.sp, color = TextMuted)
    Spacer(Modifier.height(12.dp))

    val rows = mutableListOf<Pair<String, String>>()
    fun add(label: String, value: String?) { if (value != null) rows += label to value }
    add("Run status", st.optString("run_status").ifEmpty { null }?.let { if (it.startsWith("running")) runText(st).lowercase().replaceFirstChar(Char::uppercase) else it })
    add("Fault", if (st.optBoolean("fault_active")) st.optString("fault_text") else "None")
    if (st.optBoolean("fault_active")) add("What to do", st.optString("fault_hint").ifEmpty { null })
    // Every value the drive file lists, with its label and unit (frequencies are in the headline).
    drive?.monitor?.forEach { m ->
        if (m.key == "output_frequency" || m.key == "set_frequency") return@forEach
        if (m.bitsObject != null) {
            st.optJSONObject(m.bitsObject)?.let { o ->
                val on = o.keys().asSequence().filter { o.optBoolean(it) }.toList()
                add(m.label, if (on.isEmpty()) "None" else on.joinToString(" "))
            }
        } else {
            add(m.label, num(m.key)?.let { "%.${m.decimals}f".format(it) + if (m.unit.isEmpty()) "" else " ${m.unit}" })
        }
    }
    add("Drive max frequency", num("max_frequency")?.let { "%.2f Hz".format(it) })
    add("Saved frequency (controller)", num("last_hz")?.let { "%.2f Hz".format(it) })
    add("App heartbeat age", num("heartbeat_age_s")?.let { age ->
        "%.1f s".format(age) + (num("heartbeat_timeout_s")?.let { " (motor stops after %.1f s)".format(it) } ?: "") })
    add("Stopped by watchdog", if (st.optBoolean("watchdog_tripped")) "Yes" else "No")
    add("WiFi", st.optString("wifi_mode").ifEmpty { null }?.let { m ->
        if (st.has("wifi_clients")) "$m, ${st.optInt("wifi_clients")} connected" else m })
    add("Controller uptime", num("uptime_s")?.let { val t = it.toLong(); "%d:%02d:%02d".format(t / 3600, t / 60 % 60, t % 60) })

    rows.forEach { (label, value) ->
        Row(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
            Text(label, Modifier.weight(1f), color = TextMuted)
            Text(value, fontWeight = FontWeight.Medium)
        }
        HorizontalDivider()
    }
}

@Composable
fun IoScreen(vm: VfdViewModel, ui: UiState) {
    val di = ui.status.optJSONObject("di") ?: JSONObject()
    val doState = ui.status.optJSONObject("do") ?: JSONObject()
    Text("Digital inputs", fontWeight = FontWeight.Bold)
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        di.keys().asSequence().toList().take(6).forEach { k ->
            val on = di.optBoolean(k)
            Box(Modifier.weight(1f).background(if (on) Color(0xFF2E7D32) else Color(0xFF424242), RoundedCornerShape(6.dp)).padding(6.dp),
                contentAlignment = Alignment.Center) { Text(k, fontSize = 14.sp) }
        }
    }
    Spacer(Modifier.height(16.dp))
    Text("Digital outputs (set the output's function to 'communication control' on the drive first)",
        fontWeight = FontWeight.Bold)
    ui.doBits.forEach { name ->
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Text(name, Modifier.weight(1f))
            Switch(checked = doState.optBoolean(name), onCheckedChange = { vm.setDo(name, it) })
        }
    }
    Spacer(Modifier.height(16.dp))
    Text("Analog / pulse outputs", fontWeight = FontWeight.Bold)
    val aos = ui.drive?.analogOutputs.orEmpty()
    if (aos.isEmpty()) Text("This drive has no analog outputs the controller can set.", fontSize = 14.sp, color = TextMuted)
    aos.forEach { name ->
        var v by remember { mutableFloatStateOf(0f) }
        Text("$name: %.0f %%".format(v))
        Slider(v, { v = it }, valueRange = 0f..100f, onValueChangeFinished = { vm.setAo(name, v.toDouble()) })
    }
}

@Composable
fun ParamScreen(vm: VfdViewModel, ui: UiState) {
    var code by remember { mutableStateOf("") }
    var value by remember { mutableStateOf("") }
    var persist by remember { mutableStateOf(false) }
    val persistChoice = ui.drive?.canPersistChoice == true
    Text("Read or write any function code", fontWeight = FontWeight.Bold)
    Text("Codes like ${ui.drive?.paramExample ?: "P0.01"}. Values are raw integers, as the keypad stores them " +
            "(60.00 Hz = 6000, 3.0 s = 30). Drive settings (gear menu) covers the usual settings with names and units.",
        fontSize = 14.sp, color = TextMuted)
    OutlinedTextField(code, { code = it.uppercase() }, label = { Text("Code") }, singleLine = true, modifier = Modifier.fillMaxWidth())
    OutlinedTextField(value, { value = it }, label = { Text("Value") }, singleLine = true,
        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number), modifier = Modifier.fillMaxWidth())
    if (persistChoice) Row(verticalAlignment = Alignment.CenterVertically) {
        Checkbox(persist, { persist = it }); Text("Save to EEPROM (survives power-off)")
    }
    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        Button(onClick = { vm.readParam(code) { value = it.toString() } }) { Text("Read") }
        Button(onClick = { value.toIntOrNull()?.let { vm.writeParam(code, it, persist) } }) { Text("Write") }
    }
    if (persistChoice) Text("Use RAM writes for values you change often; EEPROM has limited write cycles.",
        fontSize = 14.sp, color = TextMuted)
}

@Composable
fun SetupScreen(vm: VfdViewModel, ui: UiState) {
    val s by vm.settings.collectAsStateWithLifecycle()
    var host by remember(s) { mutableStateOf(s.host) }
    var port by remember(s) { mutableStateOf(s.port.toString()) }
    var token by remember(s) { mutableStateOf(s.token) }
    Text("Controller connection", fontWeight = FontWeight.Bold)
    Text("Hotspot mode: join the VFD-Control WiFi in the tablet's settings (password on the controller's display); " +
        "if Android warns that it has no internet, choose to stay connected. The controller is at its hotspot address " +
        "($DEFAULT_HOTSPOT_IP unless changed on the WiFi page). " +
        "When the controller joins your WiFi network instead (gear menu → WiFi), put the tablet on the same network and " +
        "use the address on the controller's display, or Find.",
        fontSize = 14.sp, color = TextMuted)
    OutlinedTextField(host, { host = it }, label = { Text("Controller address ($DEFAULT_HOTSPOT_IP on its hotspot)") }, singleLine = true, modifier = Modifier.fillMaxWidth())
    var findMsg by remember { mutableStateOf<Pair<String, Boolean>?>(null) }
    FindControllerButton(vm) { findMsg = it }
    findMsg?.let { Text(it.first, fontSize = 13.sp, color = if (it.second) Color(0xFFFF8A80) else TextMuted) }
    OutlinedTextField(port, { port = it }, label = { Text("Port") }, singleLine = true, modifier = Modifier.fillMaxWidth())
    OutlinedTextField(token, { token = it }, label = { Text("API token") }, singleLine = true, modifier = Modifier.fillMaxWidth())
    val check by vm.connectCheck.collectAsStateWithLifecycle()
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Button(onClick = { vm.saveSettings(Settings(host.trim(), port.toIntOrNull() ?: 8080, token.trim())) },
            enabled = check?.state != ConnectCheck.State.CHECKING) { Text("Save & connect") }
        if (check?.state == ConnectCheck.State.CHECKING) CircularProgressIndicator(Modifier.size(24.dp), strokeWidth = 2.dp)
    }
    ConnectCheckText(vm)
    Text("Drive: ${ui.drive?.name ?: ui.profile.ifEmpty { "unknown" }}", color = TextMuted)
    if (ui.reachable && !ui.setupRequired) {
        Spacer(Modifier.height(24.dp))
        ChangeTokenSection(vm)
    }

    if (ui.reachable && !ui.setupRequired && ui.status.has("heartbeat_timeout_s")) {
        Spacer(Modifier.height(24.dp))
        HeartbeatTimeoutSection(vm, ui)
    }

    Spacer(Modifier.height(24.dp))
    Text("Display", fontWeight = FontWeight.Bold)
    Text("How the Run and Monitor buttons in the top bar are shown.", fontSize = 14.sp, color = TextMuted)
    val style by vm.navStyle.collectAsStateWithLifecycle()
    NavStyle.values().forEach { opt ->
        Row(Modifier.fillMaxWidth().clickable { vm.setNavStyle(opt) }.padding(vertical = 2.dp),
            verticalAlignment = Alignment.CenterVertically) {
            RadioButton(selected = style == opt, onClick = { vm.setNavStyle(opt) })
            Text(opt.label)
        }
    }

    Spacer(Modifier.height(24.dp))
    Text("Versions", fontWeight = FontWeight.Bold)
    val ctx = androidx.compose.ui.platform.LocalContext.current
    val appVersion = remember {
        runCatching {
            val info = ctx.packageManager.getPackageInfo(ctx.packageName, 0)
            val code = if (android.os.Build.VERSION.SDK_INT >= 28) info.longVersionCode else @Suppress("DEPRECATION") info.versionCode.toLong()
            "${info.versionName} (build $code)"
        }.getOrDefault("unknown")
    }
    Text("App: $appVersion")
    Text("Controller firmware: " + when {
        !ui.reachable -> "not connected"
        ui.firmwareVersion.isNotEmpty() -> ui.firmwareVersion
        else -> "older than 0.4"
    })

    if (ui.initActions.isNotEmpty()) {
        Spacer(Modifier.height(24.dp))
        Text("Drive maintenance", fontWeight = FontWeight.Bold)
        var pw by remember { mutableStateOf("") }
        OutlinedTextField(pw, { pw = it }, label = { Text("Drive user password") }, singleLine = true,
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.NumberPassword), modifier = Modifier.fillMaxWidth())
        Button(onClick = { pw.toIntOrNull()?.let(vm::unlock) }) { Text("Unlock") }
        var confirm by remember { mutableStateOf<String?>(null) }
        ui.initActions.forEach { a ->
            OutlinedButton(onClick = { confirm = a }, modifier = Modifier.fillMaxWidth()) { Text(a.replace('_', ' ')) }
        }
        confirm?.let { a ->
            AlertDialog(onDismissRequest = { confirm = null },
                title = { Text("Confirm ${a.replace('_', ' ')}") },
                text = { Text("The drive must be stopped. This changes drive settings and cannot be undone from the app.") },
                confirmButton = { TextButton(onClick = { vm.init(a); confirm = null }) { Text("Do it") } },
                dismissButton = { TextButton(onClick = { confirm = null }) { Text("Cancel") } })
        }
    }
}

/** The dead-man time: how long the app may go quiet before the controller stops a running motor. */
@Composable
fun HeartbeatTimeoutSection(vm: VfdViewModel, ui: UiState) {
    val cur = ui.status.optDouble("heartbeat_timeout_s", 2.0)
    fun f(v: Double) = if (v == Math.floor(v)) "%.0f".format(v) else "%.1f".format(v)
    var text by remember(cur) { mutableStateOf(f(cur)) }
    var msg by remember { mutableStateOf<Pair<String, Boolean>?>(null) }
    Text("Heartbeat timeout", fontWeight = FontWeight.Bold)
    Text("The controller stops a running motor when this app goes quiet for this long (closed, tablet asleep, WiFi " +
        "lost). Default 2 s. Raise it a little if the motor stops by itself with \"Stopped by watchdog\" while the " +
        "tablet is fine, for example over weak WiFi. Longer means the motor keeps running longer after the tablet " +
        "really is lost.", fontSize = 14.sp, color = TextMuted)
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        OutlinedTextField(text, { text = it }, label = { Text("Seconds (1 to 10)") }, singleLine = true,
            modifier = Modifier.weight(1f), keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal))
        Button(onClick = {
            val v = text.trim().replace(',', '.').toDoubleOrNull()
            if (v == null || v < 1 || v > 10) msg = "Enter 1 to 10 seconds" to true
            else vm.setHeartbeatTimeout(v) { err -> msg = if (err == null) "Saved" to false else err to true }
        }) { Text("Save") }
    }
    msg?.let { Text(it.first, fontSize = 13.sp, color = if (it.second) Color(0xFFFF8A80) else Color(0xFF66BB6A)) }
}

/** Whether the last address change reached the controller (Settings and WiFi pages). */
@Composable
fun ConnectCheckText(vm: VfdViewModel) {
    val check by vm.connectCheck.collectAsStateWithLifecycle()
    check?.let {
        Text(it.text, fontSize = 14.sp, color = when (it.state) {
            ConnectCheck.State.OK -> Color(0xFF66BB6A)
            ConnectCheck.State.FAILED -> Color(0xFFFF8A80)
            ConnectCheck.State.CHECKING -> TextMuted
        })
    }
}
