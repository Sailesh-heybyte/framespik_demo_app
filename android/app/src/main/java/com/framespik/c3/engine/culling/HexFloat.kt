package com.framespik.c3.engine.culling

import org.json.JSONArray
import org.json.JSONObject

/** Reads floats from imaging JSON (`%a` hex floats from fpk diagnostics). */
object HexFloat {
  fun d(value: Any?): Double = when (value) {
    null -> 0.0
    is Number -> value.toDouble()
    is String -> parse(value)
    else -> 0.0
  }

  fun parse(text: String): Double {
    val s = text.trim()
    if (s.isEmpty()) return 0.0
    return try {
      if (s.startsWith("0x", ignoreCase = true) || s.contains('p', ignoreCase = true)) {
        java.lang.Double.parseDouble(s)
      } else {
        s.toDouble()
      }
    } catch (_: NumberFormatException) {
      0.0
    }
  }

  fun opt(obj: JSONObject, key: String, fallback: Double = 0.0): Double =
  if (obj.isNull(key)) fallback else d(obj.get(key))

  fun signature(obj: JSONObject): DoubleArray {
    val arr = obj.optJSONArray("signature") ?: return DoubleArray(0)
    return DoubleArray(arr.length()) { i -> d(arr.get(i)) }
  }

  fun thumbSize(obj: JSONObject): Pair<Int, Int> {
    val t = obj.optJSONArray("thumb") ?: return 0 to 0
    if (t.length() < 2) return 0 to 0
    return t.getInt(0) to t.getInt(1)
  }

  fun parseHash64(text: String?): Long {
    if (text.isNullOrBlank()) return 0L
    return try {
      text.trim().toULong().toLong()
    } catch (_: NumberFormatException) {
      0L
    }
  }
}