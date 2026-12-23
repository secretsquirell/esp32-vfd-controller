package com.example.vfdcontrol

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject
import java.security.SecureRandom

private val OK_GREEN = Color(0xFF66BB6A)
private val BAD_RED = Color(0xFFFF8A80)

/** A random token that is easy to read and type (no 0/o, 1/l/i). */
fun newToken(): String {
    val chars = "abcdefghjkmnpqrstuvwxyz23456789"
    val r = SecureRandom()
    return (1..12).map { chars[r.nextInt(chars.length)] }.joinToString("")
}

/**
 * First-time setup of a new controller: it has no API token yet. The token chosen here is saved on
 * the controller and in the app; other devices (the web page) need it too.
 */
@Composable
fun FirstRunScreen(vm: VfdViewModel) {
    val scope = rememberCoroutineScope()
    var token by remember { mutableStateOf(newToken()) }
    var pass by remember { mutableStateOf("") }
    var busy by remember { mutableStateOf(false) }
    var msg by remember { mutableStateOf<Pair<String, Boolean>?>(null) }

    Text("Set up this controller", fontWeight = FontWeight.Bold, fontSize = 18.sp)
    Text("This controller is new and has no API token yet. Choose one: the app and the web page send it with every " +
        "command, so only devices that know it can run the drive. Write it down; the web page and any other tablet need it.",
        fontSize = 13.sp, color = Color.Gray)
    Spacer(Modifier.height(8.dp))
    Row(verticalAlignment = Alignment.CenterVertically) {
        OutlinedTextField(token, { token = it.trim() }, singleLine = true, label = { Text("API token (8-64 characters, no spaces)") },
            modifier = Modifier.weight(1f))
        TextButton(onClick = { token = newToken() }) { Text("New") }
    }
    Text("Every new controller starts with the same hotspot password, so set your own (8-63 characters). " +
        "Leave it empty to keep the current one.", fontSize = 13.sp, color = Color.Gray)
    OutlinedTextField(pass, { pass = it }, singleLine = true, label = { Text("New hotspot password") },
        modifier = Modifier.fillMaxWidth())
    Spacer(Modifier.height(8.dp))
    Button(enabled = !busy, onClick = {
        when {
            token.length !in 8..64 || token.any { it <= ' ' || it > '~' } -> msg = "The token must be 8-64 characters, no spaces" to true
            pass.isNotEmpty() && pass.length !in 8..63 -> msg = "The hotspot password must be 8-63 characters" to true
            else -> scope.launch {
                busy = true
                msg = runCatching { vm.firstSetup(token, pass.ifEmpty { null }) }.fold(
                    { j -> (if (j.optInt("restart_in_s") > 0)
                        "Done. The hotspot is restarting with the new password: rejoin it in the tablet's WiFi settings."
                        else "Done. Keep a note of the token.") to false },
                    { "Setup failed: ${it.message}" to true })
                busy = false
            }
        }
    }) { Text("Finish setup") }
    msg?.let { Text(it.first, color = if (it.second) BAD_RED else OK_GREEN, fontSize = 14.sp) }
    Spacer(Modifier.height(16.dp))
    Text("Forgotten a token later? Hold the controller's BOOT button for 15 s: the token is cleared and the hotspot " +
        "password goes back to the starting one, then this page appears again.", fontSize = 12.sp, color = Color.Gray)
}

/** Which drive the controller runs: the built-in drive files, and uploaded ones. */
@Composable
fun DriveFileScreen(vm: VfdViewModel, ui: UiState) {
    val scope = rememberCoroutineScope()
    val context = LocalContext.current
    var info by remember { mutableStateOf<JSONObject?>(null) }
    var chosen by remember { mutableStateOf("") }
    var address by remember { mutableStateOf("0") }
    var msg by remember { mutableStateOf<Pair<String, Boolean>?>(null) }
    var busy by remember { mutableStateOf(false) }
    var confirmSelect by remember { mutableStateOf(false) }
    var confirmDelete by remember { mutableStateOf<String?>(null) }
    fun say(t: String, bad: Boolean = false) { msg = t to bad }

    suspend fun reload() {
        runCatching { vm.drives() }.onSuccess { j ->
            info = j
            if (chosen.isEmpty()) chosen = j.optString("selected")
            address = j.optInt("address_setting").toString()
        }.onFailure { say("Couldn't read the drive list: ${it.message}", true) }
    }
    LaunchedEffect(ui.reachable, ui.profile) { if (ui.reachable) reload() }

    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri == null) return@rememberLauncherForActivityResult
        scope.launch {
            busy = true
            val text = runCatching {
                withContext(Dispatchers.IO) {
                    context.contentResolver.openInputStream(uri)!!.use { s ->
                        val bytes = s.readBytes()
                        require(bytes.size <= 48 * 1024) { "the file is larger than 48 KB" }
                        String(bytes)
                    }
                }
            }
            text.onFailure { say("Couldn't read the file: ${it.message}", true) }
            text.onSuccess { t ->
                if (runCatching { JSONObject(t) }.isFailure) say("That isn't a JSON drive file", true)
                else runCatching { vm.uploadDrive(t) }.onSuccess { j ->
                    chosen = j.optString("id")
                    say("Uploaded ${j.optString("name")} (${j.optString("id")}). " +
                        if (j.optBoolean("active")) "It is the chosen drive: press Use this drive to restart with the new file."
                        else "It is selected below: press Use this drive.")
                    reload()
                }.onFailure { say("Upload refused: ${it.message}", true) }
            }
            busy = false
        }
    }

    Text("Drive file", fontWeight = FontWeight.Bold, fontSize = 18.sp)
    Text("The drive file tells the controller how to talk to your VFD: its Modbus registers, commands, faults and " +
        "settings. Every built-in file is in the controller's firmware; others can be uploaded (see docs/ADDING_A_DRIVE.md " +
        "in the project: Claude can write one from your drive's manual). Changing the drive restarts the controller.",
        fontSize = 13.sp, color = Color.Gray)
    Spacer(Modifier.height(8.dp))
    val j = info
    if (j == null) {
        Text(if (ui.reachable) "Loading…" else "No contact with the controller.", color = Color.Gray)
        return
    }
    val err = j.optString("error")
    Text("Running: " + if (err.isNotEmpty()) "none ($err)" else j.optString("active_name"),
        color = if (err.isNotEmpty()) BAD_RED else Color.Unspecified)
    Text("Modbus address ${j.optInt("address")}" + if (j.optInt("address_setting") == 0) " (from the drive file)" else " (set here)",
        fontSize = 13.sp, color = Color.Gray)
    Spacer(Modifier.height(8.dp))

    val list = j.optJSONArray("drives")
    for (i in 0 until (list?.length() ?: 0)) {
        val d = list!!.getJSONObject(i)
        val id = d.optString("id")
        val uploaded = d.optString("source") == "uploaded"
        Row(Modifier.fillMaxWidth().clickable { chosen = id }.padding(vertical = 2.dp), verticalAlignment = Alignment.CenterVertically) {
            RadioButton(selected = chosen == id, onClick = { chosen = id })
            Column(Modifier.weight(1f)) {
                Text(d.optString("name"))
                Text(id + (if (uploaded) " · uploaded" else " · built in") + (if (id == j.optString("selected")) " · chosen" else ""),
                    fontSize = 12.sp, color = Color.Gray)
            }
            if (uploaded && id != j.optString("selected"))
                TextButton(onClick = { confirmDelete = id }) { Text("Delete") }
        }
    }
    OutlinedTextField(address, { address = it.filter(Char::isDigit).take(3) }, singleLine = true,
        label = { Text("Modbus address (0 = the drive file's)") },
        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number), modifier = Modifier.fillMaxWidth())
    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Button(enabled = !busy && chosen.isNotEmpty(), onClick = {
            val a = address.toIntOrNull() ?: -1
            if (a !in 0..247) say("The address must be 1-247, or 0 for the drive file's", true) else confirmSelect = true
        }) { Text("Use this drive") }
        OutlinedButton(enabled = !busy && j.optBoolean("uploads"), onClick = {
            picker.launch(arrayOf("application/json", "text/plain", "application/octet-stream"))
        }) { Text("Upload a drive file") }
    }
    msg?.let { Text(it.first, color = if (it.second) BAD_RED else OK_GREEN, fontSize = 14.sp) }
    Spacer(Modifier.height(12.dp))
    Text("Before switching, set the drive's own comms settings (address, baud rate, data format, and command and " +
        "frequency source = serial port) on its keypad to match the drive file. Switching is refused while the motor runs.",
        fontSize = 12.sp, color = Color.Gray)

    if (confirmSelect) AlertDialog(
        onDismissRequest = { confirmSelect = false },
        title = { Text("Restart the controller?") },
        text = { Text("The controller restarts with the chosen drive, which drops the connection for a few seconds.") },
        confirmButton = {
            TextButton(onClick = {
                confirmSelect = false
                scope.launch {
                    busy = true
                    runCatching { vm.selectDrive(chosen, address.toIntOrNull() ?: 0) }
                        .onSuccess { say("Restarting with the new drive…") }
                        .onFailure { say("Refused: ${it.message}", true) }
                    busy = false
                }
            }) { Text("Restart") }
        },
        dismissButton = { TextButton(onClick = { confirmSelect = false }) { Text("Cancel") } })

    confirmDelete?.let { id ->
        AlertDialog(
            onDismissRequest = { confirmDelete = null },
            title = { Text("Delete $id?") },
            text = { Text("The uploaded drive file is removed from the controller.") },
            confirmButton = {
                TextButton(onClick = {
                    confirmDelete = null
                    scope.launch {
                        runCatching { vm.deleteDrive(id) }.onSuccess { say("Deleted $id"); if (chosen == id) chosen = ""; reload() }
                            .onFailure { say("Refused: ${it.message}", true) }
                    }
                }) { Text("Delete") }
            },
            dismissButton = { TextButton(onClick = { confirmDelete = null }) { Text("Cancel") } })
    }
}

/** Settings page section: change the controller's API token. */
@Composable
fun ChangeTokenSection(vm: VfdViewModel) {
    val scope = rememberCoroutineScope()
    var t by remember { mutableStateOf("") }
    var msg by remember { mutableStateOf<Pair<String, Boolean>?>(null) }
    Text("Change the controller's token", fontWeight = FontWeight.Bold)
    Text("Sets a new token on the controller and in this app. Other devices (the web page) then need the new one.",
        fontSize = 12.sp, color = Color.Gray)
    Row(verticalAlignment = Alignment.CenterVertically) {
        OutlinedTextField(t, { t = it.trim() }, singleLine = true, label = { Text("New token") }, modifier = Modifier.weight(1f))
        TextButton(onClick = { t = newToken() }) { Text("New") }
    }
    Button(onClick = {
        if (t.length !in 8..64 || t.any { it <= ' ' || it > '~' }) msg = "The token must be 8-64 characters, no spaces" to true
        else scope.launch {
            msg = runCatching { vm.changeToken(t) }.fold({ "Token changed. Keep a note of it." to false }, { "Refused: ${it.message}" to true })
        }
    }) { Text("Change token") }
    msg?.let { Text(it.first, color = if (it.second) BAD_RED else OK_GREEN, fontSize = 14.sp) }
}
