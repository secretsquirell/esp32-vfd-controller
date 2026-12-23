package com.example.vfdcontrol

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import android.widget.Toast
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import kotlinx.coroutines.delay
import org.json.JSONObject

/**
 * The controller's log (the same lines as its serial port), read over WiFi. Watching the log does
 * not keep the motor running: while it runs, only the device that started it does.
 */
@Composable
fun LogScreen(vm: VfdViewModel, modifier: Modifier = Modifier) {
    val lines by vm.log.collectAsStateWithLifecycle()
    var paused by remember { mutableStateOf(false) }
    var follow by remember { mutableStateOf(true) }
    val listState = rememberLazyListState()

    // Poll only while this page is open.
    LaunchedEffect(paused) {
        while (!paused) {
            val more = vm.fetchLog()
            delay(if (more) 100 else 1000)
        }
    }
    LaunchedEffect(lines.size, follow) {
        if (follow && lines.isNotEmpty()) listState.scrollToItem(lines.size - 1)
    }

    Column(modifier) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            Button(onClick = { paused = !paused }) { Text(if (paused) "Resume" else "Pause") }
            OutlinedButton(onClick = { vm.clearLog() }) { Text("Clear") }
            // Copy the whole log, e.g. to paste into a message when asking for help.
            val clipboard = LocalClipboardManager.current
            val context = LocalContext.current
            OutlinedButton(onClick = {
                clipboard.setText(AnnotatedString(lines.joinToString("\n") { "[${it.t}s] ${it.s}" }))
                Toast.makeText(context, "Copied ${lines.size} lines", Toast.LENGTH_SHORT).show()
            }, enabled = lines.isNotEmpty()) { Text("Copy") }
            Row(verticalAlignment = Alignment.CenterVertically) {
                Checkbox(follow, { follow = it })
                Text("Follow")
            }
        }
        Text("The same lines as the controller's serial port. Watching the log does not keep the motor running.",
            fontSize = 12.sp, color = Color.Gray, modifier = Modifier.padding(vertical = 6.dp))
        LazyColumn(
            state = listState,
            modifier = Modifier.fillMaxWidth().weight(1f)
                .background(Color(0xFF0D0F12), RoundedCornerShape(8.dp)).padding(10.dp),
        ) {
            items(lines, key = { it.n }) { l ->
                val color = when {
                    Regex("FAILED|lost|stopping|ERROR").containsMatchIn(l.s) -> Color(0xFFFF8A80)
                    l.s.contains(" -> OK") -> Color(0xFF9CCC65)
                    else -> Color(0xFFE0E0E0)
                }
                Row {
                    Text("[${l.t}s] ", fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = Color.Gray)
                    Text(l.s, fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = color)
                }
            }
        }
    }
}

/** Who is running the motor, when it isn't this device. */
fun ownerText(st: JSONObject): String? {
    if (!st.has("run_owner") || st.isNull("run_owner")) return null
    val owner = st.optString("run_owner")
    return if (owner == st.optString("you")) "This device is running the motor."
    else "Motor started from $owner. Only that device keeps it running; STOP works from here."
}
