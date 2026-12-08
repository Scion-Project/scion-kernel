package org.scion.builder

import com.dd.plist.NSArray
import com.dd.plist.NSData
import com.dd.plist.NSDictionary
import com.dd.plist.PropertyListParser
import java.io.Closeable
import java.io.File
import java.io.OutputStream
import java.io.RandomAccessFile
import java.util.zip.Inflater

/** A donor disk image (.dmg) could not be read. Fails closed on every anomaly. */
class DmgException(message: String, cause: Throwable? = null) : Exception(message, cause)

/** UDIF chunk types as they appear in a "mish" block table entry. */
object DmgChunks {
    const val SECTOR = 512
    const val ZERO = 0x00000000
    const val RAW = 0x00000001
    const val IGNORE = 0x00000002
    const val COMMENT = 0x7FFFFFFE
    const val ADC = 0x80000004
    const val ZLIB = 0x80000005
    const val BZIP2 = 0x80000006
    const val LZFSE = 0x80000007
    const val LZMA = 0x80000008
    const val LAST = -1 // 0xFFFFFFFF
}

/** One UDIF chunk: a run of output sectors backed by bytes in the file. */
class DmgChunk(
    val type: Int,
    val outOffset: Long,
    val outLength: Long,
    val inOffset: Long,
    val inLength: Long,
)

/** One partition of the image: its block table ("mish") and its chunks. */
class DmgPartition(
    val name: String,
    val id: Long,
    val startSector: Long,
    val sectorCount: Long,
    val chunks: List<DmgChunk>,
) {
    val outOffset: Long get() = startSector * DmgChunks.SECTOR
    val outLength: Long get() = sectorCount * DmgChunks.SECTOR
}

/**
 * Read-only random access into a UDIF disk image (.dmg), the container of the
 * donor APFS partitions inside an IPSW. Ported from tools/apfs/dmg.py and kept
 * bounded: every structure has a size cap, every chunk is checked against the
 * file, and unsupported chunk compression fails closed with a clear message.
 *
 * The LZFSE decoder is injected so JVM tests can run without the NDK library;
 * the app wires [LzfseDecoder.decode].
 */
class DmgReader(
    private val image: File,
    private val lzfseDecode: LzfseDecode?,
    private val maxOutputBytes: Long = 8L * 1024L * 1024L * 1024L,
    private val maxChunkBytes: Long = 64L * 1024L * 1024L,
    private val maxPlistBytes: Long = 64L * 1024L * 1024L,
) : Closeable {

    private val file: RandomAccessFile = RandomAccessFile(image, "r")
    private val fileLength: Long
    private val dataForkOffset: Long
    val sectorCount: Long
        private set
    val partitions: List<DmgPartition>
        private set

    private var cacheKey: Long = -1L
    private var cacheBytes: ByteArray? = null

    init {
        fileLength = try {
            file.length()
        } catch (error: Exception) {
            throw DmgException("Taille de l'image illisible.", error)
        }
        if (fileLength < KOLY_TRAILER) {
            throw DmgException("Image trop courte pour un UDIF : " + image.name)
        }
        val koly = readAt(fileLength - KOLY_TRAILER, KOLY_TRAILER)
        if (u32be(koly, 0) != KOLY_MAGIC) {
            throw DmgException("Pas de koly UDIF en fin d'image : " + image.name)
        }
        val version = u32be(koly, 4)
        if (version != 4u) {
            throw DmgException("Version UDIF non prise en charge : $version.")
        }
        dataForkOffset = u64be(koly, 0x18).toLong()
        val dataForkLength = u64be(koly, 0x20).toLong()
        if (dataForkOffset < 0 || dataForkLength < 0 ||
            dataForkOffset + dataForkLength > fileLength) {
            throw DmgException("Data fork UDIF hors du fichier.")
        }
        val xmlOffset = u64be(koly, 0xD8).toLong()
        val xmlLength = u64be(koly, 0xE0).toLong()
        if (xmlLength <= 0L || xmlLength > maxPlistBytes ||
            xmlOffset <= 0L || xmlOffset + xmlLength > fileLength) {
            throw DmgException("Bloc XML UDIF absent ou hors limites.")
        }
        sectorCount = u64be(koly, 0x1EC).toLong()
        if (sectorCount < 0 || sectorCount * DmgChunks.SECTOR > maxOutputBytes) {
            throw DmgException("Image UDIF trop grande : $sectorCount secteurs.")
        }
        partitions = readPartitions(xmlOffset, xmlLength)
    }

    override fun close() {
        file.close()
    }

    /** The partition whose output range contains [outOffset]. */
    fun partitionAt(outOffset: Long): DmgPartition =
        partitions.firstOrNull { outOffset >= it.outOffset && outOffset < it.outOffset + it.outLength }
            ?: throw DmgException("Aucune partition UDIF a l'offset $outOffset.")

    /** Bounded random read inside one partition's output range. */
    fun read(partition: DmgPartition, offset: Long, length: Int): ByteArray {
        if (length < 0) throw DmgException("Lecture de longueur negative.")
        if (offset < 0 || offset + length > partition.outLength) {
            throw DmgException("Lecture hors de la partition " + partition.name + ".")
        }
        val out = ByteArray(length)
        if (length == 0) return out
        val end = offset + length
        for (chunk in partition.chunks) {
            val chunkEnd = chunk.outOffset + chunk.outLength
            if (chunkEnd <= offset) continue
            if (chunk.outOffset >= end) break
            val decoded = decodeChunk(chunk) ?: continue // zero/ignore: leave zeros
            val from = maxOf(offset, chunk.outOffset)
            val to = minOf(end, chunkEnd)
            System.arraycopy(decoded, (from - chunk.outOffset).toInt(),
                out, (from - offset).toInt(), (to - from).toInt())
        }
        return out
    }

    /** Streaming copy of a partition range into [out], [sliceBytes] at a time. */
    fun copyTo(partition: DmgPartition, offset: Long, length: Long,
               out: OutputStream, sliceBytes: Int = 1024 * 1024) {
        if (offset < 0 || length < 0 || offset + length > partition.outLength) {
            throw DmgException("Copie hors de la partition " + partition.name + ".")
        }
        var done = 0L
        while (done < length) {
            val n = minOf(sliceBytes.toLong(), length - done).toInt()
            out.write(read(partition, offset + done, n))
            done += n
        }
    }

    // ------------------------------------------------------------------ setup

    private fun readPartitions(xmlOffset: Long, xmlLength: Long): List<DmgPartition> {
        val xml = readAt(xmlOffset, xmlLength.toInt())
        val root = try {
            PropertyListParser.parse(xml) as NSDictionary
        } catch (error: Exception) {
            throw DmgException("Pliste XML UDIF illisible.", error)
        }
        val resourceFork = root["resource-fork"] as? NSDictionary
            ?: throw DmgException("Pliste UDIF sans resource-fork.")
        val blkx = resourceFork["blkx"] as? NSArray
            ?: throw DmgException("Pliste UDIF sans table blkx.")
        val tables = ArrayList<DmgPartition>()
        for (i in 0 until blkx.count()) {
            val entry = blkx.array()[i] as? NSDictionary
                ?: throw DmgException("Entree blkx $i invalide.")
            val name = (entry["Name"])?.toString() ?: "blkx-$i"
            val id = (entry["ID"] as? com.dd.plist.NSNumber)?.longValue() ?: -1L
            val data = entry["Data"] as? NSData
                ?: throw DmgException("Table blkx $i sans donnees mish.")
            tables.add(parseMish(name, id, data.bytes()))
        }
        if (tables.isEmpty()) throw DmgException("Aucune table blkx dans l'image.")
        return tables.sortedBy { it.startSector }
    }

    private fun parseMish(name: String, id: Long, blob: ByteArray): DmgPartition {
        if (blob.size < 0xCC || u32be(blob, 0) != MISH_MAGIC) {
            throw DmgException("Table mish invalide : $name.")
        }
        val startSector = u64be(blob, 8).toLong()
        val sectorCount = u64be(blob, 16).toLong()
        val dataOffset = u64be(blob, 24).toLong()
        if (startSector < 0 || sectorCount < 0 ||
            sectorCount * DmgChunks.SECTOR > maxOutputBytes) {
            throw DmgException("Partition UDIF trop grande : $name.")
        }
        if (dataOffset < 0) throw DmgException("Offset de donnees mish negatif : $name.")
        val nchunks = u32be(blob, 0xC8).toInt()
        if (blob.size < 0xCC + nchunks * 40) {
            throw DmgException("Table mish tronquee : $name.")
        }
        val chunks = ArrayList<DmgChunk>(nchunks)
        var off = 0xCC
        for (i in 0 until nchunks) {
            val type = u32be(blob, off).toInt()
            val csec = u64be(blob, off + 8).toLong()
            val ccnt = u64be(blob, off + 16).toLong()
            val coff = u64be(blob, off + 24).toLong()
            val clen = u64be(blob, off + 32).toLong()
            off += 40
            if (type == DmgChunks.LAST || type == DmgChunks.COMMENT) continue
            val outOffset = (startSector + csec) * DmgChunks.SECTOR
            val outLength = ccnt * DmgChunks.SECTOR
            if (csec < 0 || ccnt < 0 || outLength > maxChunkBytes ||
                outOffset + outLength > sectorCount * DmgChunks.SECTOR) {
                throw DmgException("Chunk hors de la partition $name (type 0x" +
                    type.toLong().toString(16) + ").")
            }
            val inOffset = dataOffset + coff
            if (coff < 0 || clen < 0 || inOffset > fileLength ||
                inOffset + clen > fileLength) {
                throw DmgException("Chunk en dehors du fichier : $name (type 0x" +
                    type.toLong().toString(16) + ").")
            }
            chunks.add(DmgChunk(type, outOffset, outLength, inOffset, clen))
        }
        chunks.sortBy { it.outOffset }
        return DmgPartition(name, id, startSector, sectorCount, chunks)
    }

    // -------------------------------------------------------------- decoding

    /** Decodes one chunk; null means the output bytes are all zero. */
    private fun decodeChunk(chunk: DmgChunk): ByteArray? {
        when (chunk.type) {
            DmgChunks.ZERO, DmgChunks.IGNORE -> return null
            DmgChunks.RAW -> {
                if (chunk.inLength != chunk.outLength) {
                    throw DmgException("Chunk RAW de taille incoherente a l'offset " +
                        chunk.outOffset + ".")
                }
                return if (chunk.inLength == 0L) ByteArray(0)
                else readCached(chunk.outOffset, chunk.inOffset, chunk.inLength)
            }
            DmgChunks.ZLIB -> return decodeZlib(chunk)
            DmgChunks.ADC -> return decodeAdc(chunk)
            DmgChunks.LZFSE -> {
                val decoder = lzfseDecode
                    ?: throw DmgException("Chunk LZFSE sans decodeur (offset " +
                        chunk.outOffset + ").")
                return decoder.decompress(readAt(chunk.inOffset, chunk.inLength.toInt()),
                    chunk.outLength.toInt())
            }
            DmgChunks.BZIP2, DmgChunks.LZMA -> throw DmgException(
                "Compression de chunk non prise en charge (0x" +
                    chunk.type.toLong().toString(16) + ") a l'offset " + chunk.outOffset + ".")
            else -> throw DmgException("Type de chunk UDIF inconnu (0x" +
                chunk.type.toLong().toString(16) + ") a l'offset " + chunk.outOffset + ".")
        }
    }

    private fun decodeZlib(chunk: DmgChunk): ByteArray {
        val src = readAt(chunk.inOffset, chunk.inLength.toInt())
        val out = ByteArray(chunk.outLength.toInt())
        val inflater = Inflater()
        inflater.setInput(src)
        try {
            var done = 0
            while (done < out.size) {
                val n = inflater.inflate(out, done, out.size - done)
                if (n == 0) {
                    if (inflater.finished() || inflater.needsInput()) break
                    throw DmgException("Chunk ZLIB bloque a l'offset " + chunk.outOffset + ".")
                }
                done += n
            }
            if (done != out.size) {
                throw DmgException("Chunk ZLIB incomplet a l'offset " + chunk.outOffset + ".")
            }
        } catch (error: DmgException) {
            throw error
        } catch (error: Exception) {
            throw DmgException("Chunk ZLIB corrompu a l'offset " + chunk.outOffset + ".", error)
        } finally {
            inflater.end()
        }
        return out
    }

    /** Apple Data Compression: a byte-oriented LZ with three kinds of opcode. */
    private fun decodeAdc(chunk: DmgChunk): ByteArray {
        val src = readAt(chunk.inOffset, chunk.inLength.toInt())
        val out = ByteArray(chunk.outLength.toInt())
        var i = 0
        var produced = 0
        while (i < src.size && produced < out.size) {
            val b = src[i].toInt() and 0xFF
            if (b and 0x80 != 0) { // literal run, 1..128 bytes
                val n = (b and 0x7F) + 1
                if (i + 1 + n > src.size || produced + n > out.size) {
                    throw DmgException("Chunk ADC corrompu a l'offset " + chunk.outOffset + ".")
                }
                System.arraycopy(src, i + 1, out, produced, n)
                i += 1 + n
                produced += n
            } else if (b and 0x40 != 0) { // long match: 4..67 bytes, distance <= 65535
                if (i + 3 > src.size) {
                    throw DmgException("Chunk ADC corrompu a l'offset " + chunk.outOffset + ".")
                }
                val n = (b and 0x3F) + 4
                val dist = ((src[i + 1].toInt() and 0xFF) shl 8) or (src[i + 2].toInt() and 0xFF)
                i += 3
                produced = adcCopyMatch(out, produced, dist, n, chunk.outOffset)
            } else { // short match: 3..10 bytes, distance <= 1023
                if (i + 2 > src.size) {
                    throw DmgException("Chunk ADC corrompu a l'offset " + chunk.outOffset + ".")
                }
                val n = ((b and 0x3C) shr 2) + 3
                val dist = ((b and 0x03) shl 8) or (src[i + 1].toInt() and 0xFF)
                i += 2
                produced = adcCopyMatch(out, produced, dist, n, chunk.outOffset)
            }
        }
        if (produced != out.size) {
            throw DmgException("Chunk ADC incomplet a l'offset " + chunk.outOffset + ".")
        }
        return out
    }

    private fun adcCopyMatch(out: ByteArray, produced: Int, dist: Int, n: Int, chunkOffset: Long): Int {
        if (dist < 1 || dist > produced || produced + n > out.size) {
            throw DmgException("Chunk ADC corrompu a l'offset $chunkOffset.")
        }
        var from = produced - dist
        for (k in 0 until n) {
            out[produced + k] = out[from + k]
        }
        return produced + n
    }

    // ------------------------------------------------------------------ file

    private fun readAt(offset: Long, length: Int): ByteArray {
        if (length < 0 || offset < 0 || offset + length > fileLength) {
            throw DmgException("Lecture hors du fichier : " + image.name)
        }
        val buffer = ByteArray(length)
        file.seek(offset)
        var done = 0
        while (done < length) {
            val n = file.read(buffer, done, length - done)
            if (n <= 0) throw DmgException("Fichier UDIF tronque : " + image.name)
            done += n
        }
        return buffer
    }

    /** One-entry decoded-chunk cache; sequential reads hit it nearly always. */
    private fun readCached(outOffset: Long, inOffset: Long, length: Long): ByteArray {
        if (cacheKey == outOffset) {
            val cached = cacheBytes
            if (cached != null && cached.size.toLong() == length) return cached
        }
        val bytes = readAt(inOffset, length.toInt())
        cacheKey = outOffset
        cacheBytes = bytes
        return bytes
    }

    companion object {
        private const val KOLY_TRAILER = 512
        // (not "const": Kotlin's const val does not take unsigned types)
        private val KOLY_MAGIC: UInt = 0x6B6F6C79u // 'koly'
        private val MISH_MAGIC: UInt = 0x6D697368u // 'mish'

        fun u32be(buffer: ByteArray, offset: Int): UInt =
            (((buffer[offset].toLong() and 0xFF) shl 24) or
             ((buffer[offset + 1].toLong() and 0xFF) shl 16) or
             ((buffer[offset + 2].toLong() and 0xFF) shl 8) or
             (buffer[offset + 3].toLong() and 0xFF)).toUInt()

        fun u64be(buffer: ByteArray, offset: Int): ULong {
            var value = 0uL
            for (k in 0 until 8) {
                value = (value shl 8) or (buffer[offset + k].toLong().and(0xFF)).toULong()
            }
            return value
        }
    }
}
