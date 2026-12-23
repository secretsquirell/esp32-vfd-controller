package com.example.vfdcontrol

import org.json.JSONArray
import org.json.JSONObject
import kotlin.math.pow
import kotlin.math.roundToInt

/**
 * One drive parameter shown on the Drive settings screen.
 *
 * Values travel to and from the drive as raw integers; [decimals] says where the keypad puts the
 * decimal point (P0.17 = 30 is shown as 3.0 s). [recommended] is the raw value the drive file
 * suggests, or null when it comes from the motor nameplate. All of it comes from the controller's
 * drive definition file (drives/<id>.json, GET /api/drive).
 */
data class ParamDef(
    val code: String,
    val name: String,
    val decimals: Int = 0,
    val unit: String = "",
    val recommended: Int? = null,
    val options: List<Pair<Int, String>>? = null,
    val note: String = "",
    val min: Int = 0,
    val max: Int = 65535,
    /** Changing it from the app would cut the app off from the drive; keypad only. */
    val locked: Boolean = false,
    /** Recommended value worked out from another parameter: raw(param) × factor, clamped to min..max. */
    val recommendedFrom: RecommendedFrom? = null,
    /** > 0: the keypad shows this many digits, each a separate setting, and the drive stores them as hex
     *  (keypad 133 = register 0x133 = 307). Shown and typed the way the keypad shows them. */
    val hexDigits: Int = 0,
) {
    /** The value as the keypad shows it, without the unit. */
    fun shown(raw: Int): String = when {
        hexDigits > 0 -> raw.toString(16).uppercase().padStart(hexDigits, '0')
        decimals == 0 -> raw.toString()
        else -> "%.${decimals}f".format(raw / 10.0.pow(decimals))
    }

    fun format(raw: Int): String {
        options?.firstOrNull { it.first == raw }?.let { return "${it.second} (${shown(raw)})" }
        val v = shown(raw)
        return if (unit.isEmpty()) v else "$v $unit"
    }

    /** Text the edit field starts with, without the unit. */
    fun editText(raw: Int): String = shown(raw)

    /** Parse what the user typed into a raw value, or return an error message. */
    fun parse(text: String): Result<Int> {
        if (hexDigits > 0) {
            val h = text.trim().uppercase()
            if (h.isEmpty() || h.length > hexDigits || !h.all { it in '0'..'9' || it in 'A'..'F' })
                return Result.failure(IllegalArgumentException("Enter up to $hexDigits digits, as on the keypad"))
            return Result.success(h.toInt(16))
        }
        val t = text.trim().replace(',', '.')
        val d = t.toDoubleOrNull() ?: return Result.failure(IllegalArgumentException("Enter a number"))
        val parts = t.split('.')
        if (parts.size == 2 && parts[1].length > decimals)
            return Result.failure(IllegalArgumentException(
                if (decimals == 0) "Whole numbers only" else "At most $decimals decimal place${if (decimals > 1) "s" else ""}"))
        val raw = (d * 10.0.pow(decimals)).roundToInt()
        if (raw < min || raw > max)
            return Result.failure(IllegalArgumentException("Allowed range: ${editText(min)} to ${editText(max)}${if (unit.isEmpty()) "" else " $unit"}"))
        return Result.success(raw)
    }
}

data class RecommendedFrom(val param: String, val factor: Double, val min: Int?, val max: Int?)

data class ParamGroup(val title: String, val note: String, val params: List<ParamDef>)

/** One monitor value the controller reports in /api/status, with its label and unit. */
data class MonitorDef(val key: String, val label: String, val unit: String, val decimals: Int,
                      val bitsObject: String? = null)

/**
 * What the app knows about the drive the controller was built for, parsed from its drive file.
 * Everything drive-specific in the app (settings list, monitor labels, parameter code style) comes
 * from here, so one app works with any drive.
 */
data class DriveInfo(
    val id: String,
    val name: String,
    val paramExample: String,
    val canPersistChoice: Boolean,
    val maxFrequencyParam: String,
    val groups: List<ParamGroup>,
    val footer: String,
    val monitor: List<MonitorDef>,
    val analogOutputs: List<String>,
) {
    val params: List<ParamDef> get() = groups.flatMap { it.params }

    /** What the drive should hold for this parameter, if the file says (some values follow another one). */
    fun recommendedFor(def: ParamDef, values: Map<String, Int>): Int? {
        val rf = def.recommendedFrom ?: return def.recommended
        val src = values[rf.param]?.takeIf { it > 0 } ?: return null
        var v = (src * rf.factor).roundToInt()
        rf.min?.let { v = maxOf(v, it) }
        rf.max?.let { v = minOf(v, it) }
        return v
    }

    companion object {
        private fun JSONArray?.objects(): List<JSONObject> =
            if (this == null) emptyList() else List(length()) { getJSONObject(it) }

        private fun options(o: JSONObject, sets: JSONObject?): List<Pair<Int, String>>? {
            val raw = o.opt("options") ?: return null
            val arr = when (raw) {
                is JSONArray -> raw
                is String -> sets?.optJSONArray(raw) ?: return null
                else -> return null
            }
            return arr.objects().map { it.getInt("value") to it.optString("label") }
        }

        fun parse(d: JSONObject): DriveInfo {
            val sets = d.optJSONObject("option_sets")
            val groups = d.optJSONArray("settings").objects().map { g ->
                ParamGroup(g.optString("title"), g.optString("note"), g.optJSONArray("params").objects().map { p ->
                    val rf = p.optJSONObject("recommended_from")?.let {
                        RecommendedFrom(it.getString("param"), it.optDouble("factor", 1.0),
                            if (it.has("min")) it.getInt("min") else null, if (it.has("max")) it.getInt("max") else null)
                    }
                    ParamDef(
                        code = p.getString("code"),
                        name = p.optString("name", p.getString("code")),
                        decimals = p.optInt("decimals", 0),
                        unit = p.optString("unit"),
                        recommended = if (p.has("recommended") && !p.isNull("recommended")) p.getInt("recommended") else null,
                        options = options(p, sets),
                        note = p.optString("note"),
                        min = p.optInt("min", 0),
                        max = p.optInt("max", 65535),
                        locked = p.optBoolean("locked"),
                        recommendedFrom = rf,
                        hexDigits = p.optInt("hex_digits", 0),
                    )
                })
            }
            val rules = d.optJSONObject("parameters")?.optJSONArray("rules").objects()
            val monitor = d.optJSONArray("monitor").objects().map { m ->
                MonitorDef(m.getString("key"), m.optString("label", m.getString("key")), m.optString("unit"),
                    m.optInt("decimals", 2), if (m.has("bits")) m.optString("object", m.getString("key")) else null)
            }
            return DriveInfo(
                id = d.optString("id"),
                name = d.optString("name", d.optString("id")),
                paramExample = d.optJSONObject("parameters")?.optString("example").orEmpty().ifEmpty { "P0.01" },
                canPersistChoice = rules.any { it.has("ram_base") || it.has("persist_function") },
                maxFrequencyParam = d.optJSONObject("frequency")?.optJSONObject("max_frequency")?.optString("param").orEmpty(),
                groups = groups,
                footer = d.optString("settings_footer"),
                monitor = monitor,
                analogOutputs = d.optJSONObject("outputs")?.optJSONArray("analog").objects().map { it.getString("name") },
            )
        }
    }
}
