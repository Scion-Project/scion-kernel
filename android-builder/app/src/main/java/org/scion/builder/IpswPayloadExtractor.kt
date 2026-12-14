package org.scion.builder

import java.io.File
import java.io.FileOutputStream
import java.util.Enumeration
import java.util.zip.CRC32
import java.util.zip.ZipEntry
import java.util.zip.ZipFile

data class IpswExtractionResult(
    val directory: File,
    val files: List<File>,
    val totalBytes: Long,
)

class IpswExtractionException(message: String, cause: Throwable? = null) : Exception(message, cause)

/**
 * Extracts only the four donor payload members selected by the pinned 20F66 recipe.
 * Every member is streamed to a private .part file, bounded by its ZIP64 central-directory
 * size, CRC checked, fsynced and atomically renamed. No archive path is ever used as a path.
 */
object IpswPayloadExtractor {
    const val BUILD_RESERVE_BYTES = 8L * 1024L * 1024L * 1024L
    const val MAX_MEMBER_BYTES = 8L * 1024L * 1024L * 1024L
    const val MAX_TOTAL_BYTES = 10L * 1024L * 1024L * 1024L
    private const val BUFFER_BYTES = 1024 * 1024

    val payloadMembers = listOf(
        "096-04088-077.dmg",
        "096-04666-078.dmg",
        "096-03536-083.dmg",
        "Firmware/all_flash/DeviceTree.d22ap.im4p",
    )

    fun extract(
        ipsw: File,
        workspace: File,
        availableBytes: Long,
        reserveBytes: Long = BUILD_RESERVE_BYTES,
        onProgress: (Long, Long) -> Unit = { _, _ -> },
    ): IpswExtractionResult {
        if (!ipsw.isFile || !ipsw.canRead()) {
            throw IpswExtractionException("L'IPSW importé est absent ou illisible.")
        }
        if (!workspace.isDirectory && !workspace.mkdirs()) {
            throw IpswExtractionException("Impossible de créer le répertoire privé d'extraction.")
        }

        try {
            ZipFile(ipsw).use { zip ->
                val entries = HashMap<String, ZipEntry>()
                val duplicates = HashSet<String>()
                val all: Enumeration<out ZipEntry> = zip.entries()
                while (all.hasMoreElements()) {
                    val entry = all.nextElement()
                    if (entry.name in payloadMembers) {
                        if (entries.put(entry.name, entry) != null) duplicates.add(entry.name)
                    }
                }
                if (duplicates.isNotEmpty()) {
                    throw IpswExtractionException("Membres IPSW dupliqués : " + duplicates.sorted().joinToString(", "))
                }
                val missing = payloadMembers.filterNot(entries::containsKey)
                if (missing.isNotEmpty()) {
                    throw IpswExtractionException("Membres IPSW absents : " + missing.joinToString(", "))
                }

                val ordered = payloadMembers.map { name ->
                    val entry = entries.getValue(name)
                    if (entry.isDirectory || entry.size <= 0L || entry.size > MAX_MEMBER_BYTES) {
                        throw IpswExtractionException("Taille de membre hors limites : " + name)
                    }
                    if (entry.method != ZipEntry.STORED && entry.method != ZipEntry.DEFLATED) {
                        throw IpswExtractionException("Méthode ZIP non prise en charge : " + name)
                    }
                    if (entry.crc < 0L) {
                        throw IpswExtractionException("CRC absent dans le répertoire ZIP : " + name)
                    }
                    entry
                }
                val total = ordered.fold(0L) { acc, entry ->
                    if (Long.MAX_VALUE - acc < entry.size) throw IpswExtractionException("Débordement de taille IPSW.")
                    acc + entry.size
                }
                if (total > MAX_TOTAL_BYTES) {
                    throw IpswExtractionException("Les payloads dépassent la limite totale de 10 Gio.")
                }
                val required = if (Long.MAX_VALUE - total < reserveBytes) Long.MAX_VALUE else total + reserveBytes
                if (availableBytes < required) {
                    throw IpswExtractionException(
                        "Espace libre insuffisant : $availableBytes octets disponibles, $required requis " +
                            "(payloads + réserve de construction)."
                    )
                }

                val outputDir = File(workspace, "payloads")
                if (!outputDir.exists() && !outputDir.mkdirs()) {
                    throw IpswExtractionException("Impossible de créer le répertoire payloads.")
                }
                val canonicalDir = outputDir.canonicalFile
                val outputFiles = ArrayList<File>(ordered.size)
                var completed = 0L
                onProgress(0L, total)

                for (entry in ordered) {
                    val target = File(canonicalDir, entry.name.substringAfterLast('/'))
                    val part = File(canonicalDir, target.name + ".part")
                    if (part.exists() && !part.delete()) {
                        throw IpswExtractionException("Impossible de supprimer un fichier partiel précédent : " + part.name)
                    }
                    val crc = CRC32()
                    var written = 0L
                    try {
                        zip.getInputStream(entry).use { input ->
                            FileOutputStream(part).use { output ->
                                val buffer = ByteArray(BUFFER_BYTES)
                                while (true) {
                                    val count = input.read(buffer)
                                    if (count < 0) break
                                    written += count.toLong()
                                    if (written > entry.size || written > MAX_MEMBER_BYTES) {
                                        throw IpswExtractionException("Le membre dépasse sa taille annoncée : " + entry.name)
                                    }
                                    crc.update(buffer, 0, count)
                                    output.write(buffer, 0, count)
                                    onProgress(completed + written, total)
                                }
                                output.fd.sync()
                            }
                        }
                        if (written != entry.size || crc.value != entry.crc) {
                            throw IpswExtractionException(
                                "Taille ou CRC incorrect après extraction : " + entry.name
                            )
                        }
                        if (target.exists() && !target.delete()) {
                            throw IpswExtractionException("Impossible de remplacer " + target.name)
                        }
                        if (!part.renameTo(target)) {
                            throw IpswExtractionException("Impossible de finaliser " + target.name)
                        }
                        outputFiles.add(target)
                        completed += written
                    } catch (error: Exception) {
                        part.delete()
                        throw error
                    }
                }
                onProgress(total, total)
                return IpswExtractionResult(canonicalDir, outputFiles, total)
            }
        } catch (error: IpswExtractionException) {
            throw error
        } catch (error: Exception) {
            throw IpswExtractionException("Échec de lecture ZIP64 : " + (error.message ?: error.javaClass.simpleName), error)
        }
    }
}
