package org.scion.builder

import android.content.Context
import android.net.Uri
import android.os.StatFs
import android.provider.OpenableColumns
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.InputStream
import java.security.MessageDigest

class WorkspaceImporter(context: Context) {
    private val app = context.applicationContext
    private val preferences = app.getSharedPreferences("ipsw-import", Context.MODE_PRIVATE)

    fun copyIntoWorkspace(uri: Uri, onProgress: (Long, Long) -> Unit): File {
        val size = querySize(uri)
            ?: throw IllegalStateException("Le fournisseur de fichiers ne donne pas la taille du fichier.")
        if (size != IpswInspector.EXPECTED_IPSW_BYTES) {
            throw IllegalStateException(
                "Ce fichier fait " + size + " octets ; le profil pris en charge exige " +
                    IpswInspector.EXPECTED_IPSW_BYTES + " octets."
            )
        }

        val workspace = File(app.filesDir, "ipsw-workspace")
        if (!workspace.exists() && !workspace.mkdirs()) {
            throw IllegalStateException("Impossible de créer l'espace de travail privé.")
        }
        val partial = File(workspace, "donor.ipsw.part")
        val finalFile = File(workspace, "donor.ipsw")
        val sameSource = preferences.getString("uri", null) == uri.toString() &&
            preferences.getLong("size", -1L) == size
        val resume = sameSource && partial.isFile && partial.length() in 1L..size
        val offset = if (resume) partial.length() else 0L
        val available = StatFs(workspace.absolutePath).availableBytes
        val required = (size - offset) + BUILD_TEMP_RESERVE_BYTES
        if (available < required) {
            throw IllegalStateException(
                "Espace libre insuffisant : " + available + " octets disponibles, " +
                    required + " requis (copie IPSW + réserve de construction)."
            )
        }
        if (!resume) {
            partial.delete()
            preferences.edit().putString("uri", uri.toString()).putLong("size", size).apply()
        }

        val digest = MessageDigest.getInstance("SHA-256")
        if (offset > 0L) {
            FileInputStream(partial).use { input -> updateDigest(input, digest) }
        }

        app.contentResolver.openInputStream(uri)?.use { input ->
            skipExactly(input, offset)
            FileOutputStream(partial, offset > 0L).use { output ->
                val buffer = ByteArray(COPY_BUFFER_BYTES)
                var copied = offset
                var nextReport = copied
                while (true) {
                    val count = input.read(buffer)
                    if (count < 0) break
                    output.write(buffer, 0, count)
                    digest.update(buffer, 0, count)
                    copied += count.toLong()
                    if (copied > size) {
                        throw IllegalStateException("Le fichier source a grandi pendant la copie.")
                    }
                    if (copied - nextReport >= PROGRESS_INTERVAL_BYTES) {
                        output.fd.sync()
                        onProgress(copied, size)
                        nextReport = copied
                    }
                }
                output.fd.sync()
                if (copied != size) {
                    throw IllegalStateException("Copie incomplète : " + copied + " / " + size + " octets.")
                }
            }
        } ?: throw IllegalStateException("Impossible d'ouvrir le fichier sélectionné.")

        val hash = digest.digest().joinToString("") { byte ->
            "%02x".format(byte.toInt() and 0xff)
        }
        if (finalFile.exists() && !finalFile.delete()) {
            throw IllegalStateException("Impossible de remplacer l'ancien IPSW importé.")
        }
        if (!partial.renameTo(finalFile)) {
            throw IllegalStateException("Impossible de finaliser le fichier IPSW importé.")
        }
        File(workspace, "donor.ipsw.sha256").writeText(hash + "  donor.ipsw\n")
        preferences.edit().remove("uri").remove("size").apply()
        onProgress(size, size)
        return finalFile
    }

    private fun querySize(uri: Uri): Long? =
        app.contentResolver.query(uri, arrayOf(OpenableColumns.SIZE), null, null, null)?.use { cursor ->
            if (!cursor.moveToFirst() || cursor.isNull(0)) null else cursor.getLong(0)
        }

    private fun skipExactly(input: InputStream, bytes: Long) {
        var remaining = bytes
        val discard = ByteArray(COPY_BUFFER_BYTES)
        while (remaining > 0L) {
            val skipped = input.skip(remaining)
            if (skipped > 0L) {
                remaining -= skipped
            } else {
                val count = input.read(discard, 0, minOf(discard.size.toLong(), remaining).toInt())
                if (count < 0) throw IllegalStateException("La source est plus courte que le point de reprise.")
                remaining -= count.toLong()
            }
        }
    }

    private fun updateDigest(input: InputStream, digest: MessageDigest) {
        val buffer = ByteArray(COPY_BUFFER_BYTES)
        while (true) {
            val count = input.read(buffer)
            if (count < 0) return
            digest.update(buffer, 0, count)
        }
    }

    companion object {
        private const val COPY_BUFFER_BYTES = 1024 * 1024
        private const val PROGRESS_INTERVAL_BYTES = 32L * 1024L * 1024L
        private const val BUILD_TEMP_RESERVE_BYTES = 8L * 1024L * 1024L * 1024L
    }
}
