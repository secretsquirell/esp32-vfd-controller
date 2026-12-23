package com.example.vfdcontrol

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import java.text.DateFormat
import java.util.Date

private val AMBER = Color(0xFFFFB300)
private val GOOD = Color(0xFF66BB6A)

/** Drive programming from the tablet: read the settings, compare with the recommended values, change them. */
@Composable
fun DriveSettingsScreen(vm: VfdViewModel, ui: UiState) {
    val ps by vm.params.collectAsStateWithLifecycle()
    var editing by remember { mutableStateOf<ParamDef?>(null) }
    var result by remember { mutableStateOf<String?>(null) }

    val drive = ui.drive
    if (drive == null || drive.groups.isEmpty()) {
        Text("Drive settings", fontWeight = FontWeight.Bold, fontSize = 18.sp)
        Text(when {
            !ui.reachable -> "No contact with the controller."
            drive != null -> "The drive file for ${drive.name} has no settings list. Use the Params page (gear menu) " +
                "to read and write codes directly."
            ui.driveError != null -> "Couldn't load the drive description from the controller (${ui.driveError}). " +
                "Controllers built before drive files were added don't have it: update the controller firmware."
            else -> "Loading the drive description…"
        }, color = Color.Gray)
        return
    }

    val running = ui.status.optString("run_status").startsWith("running")
    val codes = remember(drive) { drive.params.map { it.code } }

    // Read the drive once each time this page opens (as soon as the drive is online). A brief loss of
    // contact afterwards doesn't start another full read; "Read again" does.
    var readThisVisit by remember { mutableStateOf(false) }
    LaunchedEffect(ui.connected) {
        if (ui.connected && !readThisVisit) { readThisVisit = true; vm.readAllParams(codes) }
    }

    Text(drive.name, fontWeight = FontWeight.Bold)
    Text("The settings are read from the drive when this page opens. Tap a setting to change it. Amber marks a " +
        "value that differs from the recommended one in the drive file. The drive must be stopped to change settings.",
        fontSize = 13.sp, color = Color.Gray)
    Spacer(Modifier.height(8.dp))
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Button(onClick = { vm.readAllParams(codes) }, enabled = ui.reachable && !ps.reading) {
            Text(if (ps.reading) "Reading…" else "Read again")
        }
        if (ps.reading) CircularProgressIndicator(Modifier.size(24.dp), strokeWidth = 2.dp)
        else if (ps.lastRead > 0)
            Text("Read at ${DateFormat.getTimeInstance(DateFormat.MEDIUM).format(Date(ps.lastRead))}",
                fontSize = 12.sp, color = Color.Gray)
    }
    if (!ui.reachable && !ps.reading)
        Text("No contact with the controller, so settings can't be read or changed.", color = AMBER, fontSize = 13.sp)
    else if (ui.reachable && !ui.connected && !ps.reading)
        Text("The controller can't reach the drive (${ui.status.optString("error", "offline")}), so settings can't be " +
            "read or changed.", color = AMBER, fontSize = 13.sp)
    if (running) Text("The motor is running. Stop it to change settings.", color = AMBER, fontSize = 13.sp)
    ps.note?.let { Text(it, color = AMBER, fontSize = 13.sp) }

    drive.groups.forEach { group ->
        Spacer(Modifier.height(20.dp))
        Text(group.title, fontWeight = FontWeight.Bold, fontSize = 16.sp)
        if (group.note.isNotEmpty()) Text(group.note, fontSize = 12.sp, color = Color.Gray)
        HorizontalDivider(Modifier.padding(top = 6.dp))
        group.params.forEach { def ->
            ParamRow(def, ps, drive.recommendedFor(def, ps.values)) { editing = def }
            HorizontalDivider()
        }
    }
    if (drive.footer.isNotEmpty()) {
        Spacer(Modifier.height(20.dp))
        Text(drive.footer, fontSize = 12.sp, color = Color.Gray)
    }

    editing?.let { def ->
        EditParamDialog(def, ps, drive.recommendedFor(def, ps.values), canWrite = ui.connected && !running,
            onDismiss = { editing = null },
            onWrite = { raw ->
                vm.writeParamVerified(def, raw) { err ->
                    result = err?.let { "${def.code}: $it" } ?: "${def.code} set to ${def.format(raw)}"
                    if (err == null) editing = null
                }
            })
    }
    result?.let { msg ->
        AlertDialog(onDismissRequest = { result = null },
            text = { Text(msg) },
            confirmButton = { TextButton(onClick = { result = null }) { Text("OK") } })
    }
}

@Composable
private fun ParamRow(def: ParamDef, ps: ParamState, rec: Int?, onClick: () -> Unit) {
    val raw = ps.values[def.code]
    val differs = raw != null && rec != null && raw != rec
    Row(Modifier.fillMaxWidth().clickable(onClick = onClick).padding(vertical = 10.dp),
        verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f)) {
            Text("${def.name}${if (def.locked) "  (locked)" else ""}", fontSize = 15.sp)
            Text(def.code + (rec?.let { "  ·  recommended ${def.format(it)}" } ?: ""),
                fontSize = 12.sp, color = Color.Gray)
        }
        val err = ps.errors[def.code]
        when {
            ps.writing == def.code -> CircularProgressIndicator(Modifier.size(20.dp), strokeWidth = 2.dp)
            raw != null -> Text(def.format(raw), fontWeight = FontWeight.Bold,
                color = if (differs) AMBER else if (rec != null) GOOD else Color.Unspecified)
            err != null -> Text("error", color = AMBER, fontSize = 13.sp)
            else -> Text("—", color = Color.Gray)
        }
    }
}

@Composable
private fun EditParamDialog(def: ParamDef, ps: ParamState, rec: Int?, canWrite: Boolean, onDismiss: () -> Unit, onWrite: (Int) -> Unit) {
    val current = ps.values[def.code]
    var text by remember(def) { mutableStateOf(current?.let(def::editText) ?: "") }
    var choice by remember(def) { mutableStateOf(current ?: rec) }
    var error by remember(def) { mutableStateOf<String?>(null) }
    var confirm by remember(def) { mutableStateOf<Int?>(null) }
    val busy = ps.writing == def.code

    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text("${def.code}  ${def.name}") },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("Now: " + (current?.let(def::format) ?: (ps.errors[def.code] ?: "not read")), fontSize = 14.sp)
                if (rec != null) Text("Recommended: ${def.format(rec)}", fontSize = 14.sp, color = Color.Gray)
                if (def.note.isNotEmpty()) Text(def.note, fontSize = 13.sp, color = Color.Gray)
                ps.errors[def.code]?.let { Text("Last read: $it", fontSize = 12.sp, color = AMBER) }
                if (def.locked) {
                    Text("Read-only here.", color = AMBER)
                } else if (def.options != null) {
                    def.options.forEach { (v, label) ->
                        Row(Modifier.fillMaxWidth().selectable(selected = choice == v, onClick = { choice = v }),
                            verticalAlignment = Alignment.CenterVertically) {
                            RadioButton(selected = choice == v, onClick = { choice = v })
                            Text("$label ($v)")
                        }
                    }
                } else {
                    OutlinedTextField(text, { text = it; error = null }, singleLine = true,
                        label = { Text("New value" + if (def.unit.isEmpty()) "" else " (${def.unit})") },
                        isError = error != null,
                        supportingText = {
                            Text(error ?: def.parse(text).getOrNull()?.let { "Sent to the drive as $it" } ?: "")
                        },
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal),
                        modifier = Modifier.fillMaxWidth())
                    if (rec != null) TextButton(onClick = { text = def.editText(rec); error = null }) { Text("Use recommended") }
                }
                if (!canWrite && !def.locked) Text("Stop the motor and make sure the drive is online to write.", color = AMBER, fontSize = 13.sp)
            }
        },
        confirmButton = {
            if (!def.locked) TextButton(enabled = canWrite && !busy, onClick = {
                val raw = if (def.options != null) choice else def.parse(text).getOrElse { error = it.message; null }
                if (raw != null) confirm = raw
            }) { Text(if (busy) "Writing…" else "Write") }
        },
        dismissButton = { TextButton(onClick = onDismiss) { Text(if (def.locked) "Close" else "Cancel") } },
    )

    confirm?.let { raw ->
        AlertDialog(onDismissRequest = { confirm = null },
            title = { Text("Change ${def.code}?") },
            text = { Text("${def.name}: ${current?.let(def::format) ?: "?"} → ${def.format(raw)}") },
            confirmButton = { TextButton(onClick = { confirm = null; onWrite(raw) }) { Text("Write to drive") } },
            dismissButton = { TextButton(onClick = { confirm = null }) { Text("Cancel") } })
    }
}
