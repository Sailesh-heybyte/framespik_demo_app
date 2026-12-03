package com.framespik.c3.engine

import android.util.Log
import java.io.BufferedReader
import java.io.File
import java.io.InputStreamReader
import java.io.OutputStream
import java.io.RandomAccessFile
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket
import java.net.SocketTimeoutException
import java.nio.charset.StandardCharsets
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.TimeZone
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean

/** What the FTP server tells the engine. Called on the server's own threads. */
interface FtpListener {
  fun onLogin(user: String, ip: String)
  fun onLogout(user: String)
  fun onReceiving(user: String, fileName: String, bytes: Long)
  fun onReceived(user: String, file: File)
  fun onFailed(user: String, fileName: String, reason: String)
}

/**
 * Minimal FTP server for cameras (Sony, Canon, Nikon FTP transfer), ported from the desktop's
 * camToCloud/ftp_server.py: same commands, passive ports 2141-2200, .part files renamed on
 * success, and a camera's resend of a file cuts off an old transfer of it that went silent.
 *
 * Every camera logs in with its own user (cam1..cam5) and writes into its own folder.
 */
class FtpServer(
  private val port: Int,
  private val password: String,
  private val rootFor: (String) -> File?,
  private val listener: FtpListener,
) {
  private val running = AtomicBoolean(false)
  private var serverSocket: ServerSocket? = null
  private val pool = Executors.newCachedThreadPool()
  private val clients = ConcurrentHashMap.newKeySet<Socket>()
  private var nextPasv = PASV_PORT_START
  private val pasvLock = Any()

  fun start() {
    if (running.getAndSet(true)) return
    val socket = ServerSocket()
    socket.reuseAddress = true
    socket.bind(InetSocketAddress(port))
    serverSocket = socket
    pool.execute { acceptLoop(socket) }
    Log.i(TAG, "FTP listening on port $port")
  }

  fun stop() {
    if (!running.getAndSet(false)) return
    closeQuietly(serverSocket)
    serverSocket = null
    clients.forEach { closeQuietly(it) }
    clients.clear()
  }

  val isRunning: Boolean
    get() = running.get()

  private fun acceptLoop(socket: ServerSocket) {
    while (running.get()) {
      val client = try {
        socket.accept()
      } catch (e: Exception) {
        if (running.get()) Log.w(TAG, "accept failed: ${e.message}")
        continue
      }
      clients.add(client)
      pool.execute { handleClient(client) }
    }
  }

  // ---------- one camera connection ----------

  private class Session(val ctrl: Socket) {
    var user = ""
    var authed = false
    var root: File? = null
    var cwd = "/"
    var data: ServerSocket? = null
    var active: Socket? = null
    var rest = 0L
    var renameFrom: File? = null
  }

  private fun handleClient(ctrl: Socket) {
    val session = Session(ctrl)
    try {
      ctrl.soTimeout = CONTROL_POLL_MS
      ctrl.keepAlive = true
      val reader = BufferedReader(InputStreamReader(ctrl.getInputStream(), StandardCharsets.UTF_8))
      val out = ctrl.getOutputStream()
      send(out, "220 Framespik C3")
      while (running.get()) {
        val line = try {
          reader.readLine()
        } catch (e: SocketTimeoutException) {
          continue
        } ?: break
        val trimmed = line.trim()
        if (trimmed.isEmpty()) continue
        val space = trimmed.indexOf(' ')
        var command = (if (space < 0) trimmed else trimmed.substring(0, space)).uppercase(Locale.ROOT)
        val arg = if (space < 0) "" else trimmed.substring(space + 1).trim()
        command = ALIASES[command] ?: command
        if (!handleCommand(session, out, command, arg)) break
      }
    } catch (e: Exception) {
      Log.d(TAG, "client closed: ${e.message}")
    } finally {
      closeQuietly(session.data)
      closeQuietly(session.active)
      closeQuietly(ctrl)
      clients.remove(ctrl)
      if (session.authed) listener.onLogout(session.user)
    }
  }

  /** Returns false when the connection should close. */
  private fun handleCommand(s: Session, out: OutputStream, command: String, arg: String): Boolean {
    when (command) {
      "USER" -> {
        s.user = arg.trim().lowercase(Locale.ROOT)
        s.authed = false
        send(out, "331 Password required")
      }
      "PASS" -> {
        val root = if (passwordOk(arg)) rootFor(s.user) else null
        if (root == null) {
          send(out, "530 Login incorrect")
        } else {
          root.mkdirs()
          s.root = root
          s.authed = true
          s.cwd = "/"
          listener.onLogin(s.user, s.ctrl.inetAddress?.hostAddress ?: "")
          send(out, "230 Logged on")
        }
      }
      "QUIT" -> {
        send(out, "221 Goodbye")
        return false
      }
      "SYST" -> send(out, "215 UNIX Type: L8")
      "FEAT" -> {
        send(out, "211-Features")
        listOf(" PASV", " EPSV", " UTF8", " SIZE", " MDTM", " REST STREAM").forEach { send(out, it) }
        send(out, "211 End")
      }
      "AUTH", "PBSZ", "PROT", "CCC" -> send(out, "534 Use plain FTP (no TLS)")
      "TYPE", "OPTS", "NOOP", "MODE", "STRU", "ALLO", "SITE", "CLNT" -> send(out, "200 OK")
      "ACCT" -> send(out, "202 No account needed")
      "ABOR" -> {
        closeQuietly(s.data)
        closeQuietly(s.active)
        s.data = null
        s.active = null
        s.rest = 0
        send(out, "226 Closing data connection")
      }
      "REST" -> {
        val offset = arg.toLongOrNull()
        if (offset == null || offset < 0) {
          send(out, "501 Invalid REST offset")
        } else {
          s.rest = offset
          send(out, "350 Restarting at $offset")
        }
      }
      "PWD" -> send(out, "257 \"${s.cwd.replace("\"", "\"\"")}\"")
      "CWD" -> {
        s.cwd = virtualJoin(s.cwd, arg)
        send(out, "250 OK")
      }
      "CDUP" -> {
        s.cwd = virtualJoin(s.cwd, "..")
        send(out, "250 OK")
      }
      "MKD" -> send(out, "257 \"${virtualJoin(s.cwd, arg)}\"")
      "RMD", "DELE" -> send(out, "250 OK")
      "PASV" -> {
        val local = s.ctrl.localAddress
        val data = openPasv(local)
        if (data == null || local == null) {
          send(out, "425 Cannot open data connection")
        } else {
          replaceData(s, data)
          val host = local.hostAddress!!.replace('.', ',')
          val p = data.localPort
          send(out, "227 Entering Passive Mode ($host,${p / 256},${p % 256})")
        }
      }
      "EPSV" -> {
        if (arg.equals("ALL", ignoreCase = true)) {
          send(out, "200 OK")
        } else {
          val data = openPasv(s.ctrl.localAddress)
          if (data == null) {
            send(out, "425 Cannot open data connection")
          } else {
            replaceData(s, data)
            send(out, "229 Entering Extended Passive Mode (|||${data.localPort}|)")
          }
        }
      }
      "PORT", "EPRT" -> {
        closeQuietly(s.data)
        s.data = null
        val active = openActive(command, arg)
        if (active == null) {
          send(out, "501 Invalid PORT")
        } else {
          closeQuietly(s.active)
          s.active = active
          send(out, "200 PORT ok")
        }
      }
      "LIST", "NLST", "MLSD" -> {
        if (!s.authed) return notLoggedIn(out)
        // Cameras list a folder before sending; an empty listing is enough.
        sendData(s, out, ByteArray(0))
      }
      "SIZE", "MDTM" -> {
        if (!s.authed) return notLoggedIn(out)
        val file = safeDest(s, arg)
        if (file == null || !file.isFile) {
          send(out, "550 File not found")
        } else if (command == "SIZE") {
          send(out, "213 ${file.length()}")
        } else {
          send(out, "213 ${MDTM.format(Date(file.lastModified()))}")
        }
      }
      "STOR", "APPE", "STOU" -> {
        if (!s.authed) return notLoggedIn(out)
        val dest = safeDest(s, arg.ifEmpty { "file.bin" })
        if (dest == null) {
          send(out, "553 Invalid file name")
        } else {
          receiveFile(s, out, if (command == "STOU") uniqueDest(dest) else dest, append = command == "APPE")
        }
      }
      "RNFR" -> {
        if (!s.authed) return notLoggedIn(out)
        val src = safeDest(s, arg)
        if (src == null || !src.isFile) {
          send(out, "550 File not found")
        } else {
          s.renameFrom = src
          send(out, "350 Ready for RNTO")
        }
      }
      "RNTO" -> {
        if (!s.authed) return notLoggedIn(out)
        val src = s.renameFrom
        s.renameFrom = null
        val dest = safeDest(s, arg)
        if (src == null || dest == null) {
          send(out, "503 Bad sequence of commands")
        } else if (src == dest || src.renameTo(dest)) {
          send(out, "250 OK")
          // Some cameras send to a temp name and rename at the end (Nikon .tmp).
          if (isPhotoName(dest.name)) listener.onReceived(s.user, dest)
        } else {
          send(out, "550 Rename failed")
        }
      }
      else -> send(out, "502 Command not implemented")
    }
    return true
  }

  private fun notLoggedIn(out: OutputStream): Boolean {
    send(out, "530 Not logged in")
    return true
  }

  // ---------- receiving a file ----------

  private fun receiveFile(s: Session, out: OutputStream, dest: File, append: Boolean) {
    val offset = s.rest
    s.rest = 0
    val resume = append || offset > 0
    val tmp = File(dest.parentFile, dest.name + ".part")
    send(out, "150 Opening data connection")
    var client: Socket? = null
    val slot = claimSlot(dest)
    if (slot == null) {
      // Another live transfer of the same file is still moving bytes.
      closeData(s)
      send(out, "426 Transfer aborted")
      return
    }
    try {
      client = takeDataClient(s) ?: throw IllegalStateException("no data connection")
      client.soTimeout = STOR_POLL_MS
      val target = if (resume) dest else tmp
      dest.parentFile?.mkdirs()
      var written = offset
      RandomAccessFile(target, "rw").use { file ->
        if (resume) {
          file.seek(if (append && offset <= 0) file.length() else minOf(offset, file.length()))
        } else {
          file.setLength(0)
        }
        val input = client.getInputStream()
        val buffer = ByteArray(BUFFER)
        var silentSince = System.currentTimeMillis()
        var lastNotify = 0L
        while (true) {
          if (slot.superseded) throw IllegalStateException("superseded by a resend")
          val read = try {
            input.read(buffer)
          } catch (e: SocketTimeoutException) {
            if (System.currentTimeMillis() - silentSince >= STOR_IDLE_LIMIT_MS) throw e
            continue
          }
          if (read < 0) break
          if (read == 0) continue
          silentSince = System.currentTimeMillis()
          slot.lastRx = silentSince
          file.write(buffer, 0, read)
          written += read
          if (written - lastNotify >= NOTIFY_EVERY_BYTES) {
            lastNotify = written
            listener.onReceiving(s.user, dest.name, written)
          }
        }
        if (offset > 0) file.setLength(file.filePointer)
      }
      if (!resume) {
        if (dest.exists()) dest.delete()
        if (!tmp.renameTo(dest)) throw IllegalStateException("could not save ${dest.name}")
      }
      if (dest.length() <= 0) throw IllegalStateException("empty file")
      closeQuietly(client)
      client = null
      send(out, "226 Transfer complete")
      if (isPhotoName(dest.name)) listener.onReceived(s.user, dest)
    } catch (e: Exception) {
      tmp.delete()
      listener.onFailed(s.user, dest.name, e.message ?: "transfer failed")
      runCatching { send(out, "426 Transfer aborted") }
    } finally {
      closeQuietly(client)
      closeData(s)
      releaseSlot(dest, slot)
    }
  }

  // One live transfer per destination file (desktop _claim_stor_slot).
  private class Slot {
    @Volatile var lastRx = System.currentTimeMillis()
    @Volatile var superseded = false
    @Volatile var done = false
  }

  private val slots = ConcurrentHashMap<String, Slot>()

  private fun claimSlot(dest: File): Slot? {
    val key = dest.absolutePath
    repeat(100) {
      val mine = Slot()
      val current = slots.putIfAbsent(key, mine) ?: return mine
      if (System.currentTimeMillis() - current.lastRx < STALE_STOR_MS) return null
      current.superseded = true
      val waitUntil = System.currentTimeMillis() + 10_000
      while (!current.done && System.currentTimeMillis() < waitUntil) Thread.sleep(100)
      slots.remove(key, current)
    }
    return null
  }

  private fun releaseSlot(dest: File, slot: Slot) {
    slots.remove(dest.absolutePath, slot)
    slot.done = true
  }

  // ---------- data connections ----------

  private fun openPasv(local: InetAddress?): ServerSocket? {
    repeat(PASV_PORT_END - PASV_PORT_START + 1) {
      val port = synchronized(pasvLock) {
        val p = nextPasv
        nextPasv = if (nextPasv >= PASV_PORT_END) PASV_PORT_START else nextPasv + 1
        p
      }
      try {
        val socket = ServerSocket()
        socket.reuseAddress = true
        socket.bind(InetSocketAddress(local, port))
        socket.soTimeout = DATA_ACCEPT_MS
        return socket
      } catch (e: Exception) {
        // port busy, try the next one
      }
    }
    return null
  }

  private fun replaceData(s: Session, data: ServerSocket) {
    closeQuietly(s.data)
    closeQuietly(s.active)
    s.active = null
    s.data = data
  }

  private fun openActive(command: String, arg: String): Socket? {
    val parsed = parseActive(command, arg) ?: return null
    if (!isLanIp(parsed.first)) return null
    return try {
      Socket().apply { connect(InetSocketAddress(parsed.first, parsed.second), DATA_ACCEPT_MS) }
    } catch (e: Exception) {
      null
    }
  }

  private fun takeDataClient(s: Session): Socket? {
    s.active?.let {
      s.active = null
      return it
    }
    val data = s.data ?: return null
    s.data = null
    return try {
      data.accept()
    } finally {
      closeQuietly(data)
    }
  }

  private fun sendData(s: Session, out: OutputStream, payload: ByteArray) {
    if (s.data == null && s.active == null) {
      send(out, "425 Use PASV first")
      return
    }
    send(out, "150 Opening data connection")
    try {
      val client = takeDataClient(s)
      client?.getOutputStream()?.write(payload)
      closeQuietly(client)
      send(out, "226 Transfer complete")
    } catch (e: Exception) {
      send(out, "426 Transfer aborted")
    }
  }

  private fun closeData(s: Session) {
    closeQuietly(s.data)
    closeQuietly(s.active)
    s.data = null
    s.active = null
  }

  // ---------- paths ----------

  /** Every file lands flat in the camera's folder; folders the camera asks for are ignored. */
  private fun safeDest(s: Session, arg: String): File? {
    val root = s.root ?: return null
    val name = arg.replace('\\', '/').substringAfterLast('/').trim()
    if (name.isEmpty() || name == "." || name == "..") return null
    return File(root, name)
  }

  private fun uniqueDest(dest: File): File {
    if (!dest.exists()) return dest
    val stem = dest.nameWithoutExtension
    val ext = dest.extension
    var n = 1
    while (true) {
      val candidate = File(dest.parentFile, "${stem}_$n${if (ext.isEmpty()) "" else ".$ext"}")
      if (!candidate.exists()) return candidate
      n += 1
    }
  }

  private fun virtualJoin(cwd: String, arg: String): String {
    val parts = (if (arg.startsWith("/")) arg else "$cwd/$arg").split('/').filter { it.isNotEmpty() }
    val stack = ArrayDeque<String>()
    parts.forEach { part ->
      when (part) {
        "." -> Unit
        ".." -> stack.removeLastOrNull()
        else -> stack.addLast(part)
      }
    }
    return "/" + stack.joinToString("/")
  }

  private fun passwordOk(given: String): Boolean =
    given.filterNot { it.isWhitespace() } == password.filterNot { it.isWhitespace() }

  private fun send(out: OutputStream, line: String) {
    synchronized(out) {
      out.write("$line\r\n".toByteArray(StandardCharsets.UTF_8))
      out.flush()
    }
  }

  companion object {
    private const val TAG = "C3Ftp"
    const val PASV_PORT_START = 2141
    const val PASV_PORT_END = 2200
    private const val CONTROL_POLL_MS = 1000
    private const val DATA_ACCEPT_MS = 30_000
    private const val STOR_POLL_MS = 1000
    private const val STOR_IDLE_LIMIT_MS = 600_000L
    private const val STALE_STOR_MS = 3000L
    private const val BUFFER = 64 * 1024
    private const val NOTIFY_EVERY_BYTES = 256 * 1024L
    private val ALIASES = mapOf("XCWD" to "CWD", "XPWD" to "PWD", "XMKD" to "MKD", "XRMD" to "RMD", "XCUP" to "CDUP")
    private val IN_FLIGHT = listOf(".part", ".tmp", ".temp", ".filepart", ".partial", ".upload", ".\$\$\$", ".lck")

    private val MDTM = SimpleDateFormat("yyyyMMddHHmmss", Locale.US).apply { timeZone = TimeZone.getTimeZone("UTC") }

    /** A camera photo, not a temp name written before a rename. */
    fun isPhotoName(name: String): Boolean {
      val lower = name.lowercase(Locale.ROOT)
      if (lower.startsWith(".") || lower.startsWith("~")) return false
      return IN_FLIGHT.none { lower.endsWith(it) }
    }

    private fun parseActive(command: String, arg: String): Pair<String, Int>? {
      if (command == "EPRT") {
        val parts = arg.trim('|').split('|')
        if (parts.size < 3) return null
        val port = parts[2].toIntOrNull() ?: return null
        return parts[1].trim() to port
      }
      val bits = arg.split(',').map { it.trim() }
      if (bits.size != 6) return null
      val p1 = bits[4].toIntOrNull() ?: return null
      val p2 = bits[5].toIntOrNull() ?: return null
      return bits.take(4).joinToString(".") to (p1 * 256 + p2)
    }

    private fun isLanIp(host: String): Boolean {
      val parts = host.split('.').mapNotNull { it.toIntOrNull() }
      if (parts.size != 4) return false
      val (a, b) = parts[0] to parts[1]
      return a == 10 || (a == 192 && b == 168) || (a == 172 && b in 16..31) || (a == 169 && b == 254)
    }

    private fun closeQuietly(closeable: AutoCloseable?) {
      try {
        closeable?.close()
      } catch (e: Exception) {
        // already closed
      }
    }
  }
}
