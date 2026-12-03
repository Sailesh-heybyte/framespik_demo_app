package com.framespik.c3.engine

import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import kotlin.math.sqrt

/**
 * Groups faces into people across an event's photos. Same rule as the desktop
 * (album_v3.SAME_PERSON_COSINE): two faces are one person when the cosine of their
 * L2-normalised ArcFace embeddings is at least 0.54. Each person keeps a running centre.
 * Saved as people.json next to the photos.
 */
class People(private val file: File) {
  private class Person(
    val id: String,
    val centre: FloatArray, // sum of normalised embeddings
    var faceCount: Int,
    val photoIds: LinkedHashSet<String>,
    var coverCrop: String,
    var coverQuality: Double,
  )

  private val people = mutableListOf<Person>()
  private var nextNumber = 1

  init {
    if (file.isFile) {
      runCatching {
        val json = JSONObject(file.readText())
        nextNumber = json.optInt("nextNumber", 1)
        val list = json.getJSONArray("people")
        for (i in 0 until list.length()) {
          val item = list.getJSONObject(i)
          val centre = item.getJSONArray("centre")
          val photos = item.getJSONArray("photoIds")
          people += Person(
            item.getString("id"),
            FloatArray(centre.length()) { centre.getDouble(it).toFloat() },
            item.getInt("faceCount"),
            LinkedHashSet<String>().apply { for (j in 0 until photos.length()) add(photos.getString(j)) },
            item.optString("coverCrop"),
            item.optDouble("coverQuality", 0.0),
          )
        }
      }
    }
  }

  /** Puts one face into a person (an existing one, or a new one). Returns the person id. */
  @Synchronized
  fun assign(embedding: FloatArray, photoId: String, cropPath: String, quality: Double): String {
    val unit = normalised(embedding)
    var best: Person? = null
    var bestCos = -1.0
    people.forEach { person ->
      val cos = cosine(unit, person.centre)
      if (cos > bestCos) {
        bestCos = cos
        best = person
      }
    }
    val person = best?.takeIf { bestCos >= SAME_PERSON_COSINE } ?: Person(
      "person-${nextNumber++}",
      FloatArray(unit.size),
      0,
      LinkedHashSet(),
      cropPath,
      quality,
    ).also { people += it }
    for (i in unit.indices) person.centre[i] += unit[i]
    person.faceCount += 1
    person.photoIds += photoId
    if (quality > person.coverQuality) {
      person.coverQuality = quality
      person.coverCrop = cropPath
    }
    return person.id
  }

  @Synchronized
  fun save() {
    val list = JSONArray()
    people.forEach { person ->
      list.put(
        JSONObject()
          .put("id", person.id)
          .put("faceCount", person.faceCount)
          .put("photoIds", JSONArray(person.photoIds.toList()))
          .put("coverCrop", person.coverCrop)
          .put("coverQuality", person.coverQuality)
          .put("centre", JSONArray().apply { person.centre.forEach { put(it.toDouble()) } }),
      )
    }
    file.writeText(JSONObject().put("nextNumber", nextNumber).put("people", list).toString())
  }

  /** People for the screen (no embeddings), most photos first. */
  @Synchronized
  fun summary(): JSONArray = JSONArray().apply {
    people.sortedByDescending { it.photoIds.size }.forEach { person ->
      put(
        JSONObject()
          .put("id", person.id)
          .put("faceCount", person.faceCount)
          .put("photoCount", person.photoIds.size)
          .put("photoIds", JSONArray(person.photoIds.toList()))
          .put("coverCrop", person.coverCrop),
      )
    }
  }

  private fun normalised(v: FloatArray): FloatArray {
    var sum = 0.0
    v.forEach { sum += it * it }
    val n = sqrt(sum).coerceAtLeast(1e-9)
    return FloatArray(v.size) { (v[it] / n).toFloat() }
  }

  private fun cosine(unit: FloatArray, centre: FloatArray): Double {
    var dot = 0.0
    var norm = 0.0
    for (i in unit.indices) {
      dot += unit[i] * centre[i]
      norm += centre[i] * centre[i]
    }
    return if (norm <= 0.0) -1.0 else dot / sqrt(norm)
  }

  companion object {
    const val SAME_PERSON_COSINE = 0.54
  }
}
