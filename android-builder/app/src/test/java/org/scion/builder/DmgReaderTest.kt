package org.scion.builder

import com.dd.plist.NSArray
import com.dd.plist.NSData
import com.dd.plist.NSDictionary
import com.dd.plist.NSNumber
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayOutputStream
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.Deflater

class DmgReaderTest {

    private val raw = ByteArray(512) { 'R'.code.toByte() }
    private val zlibPlain = ByteArray(1024) { ('a' + (it % 26)).code.toByte() }
    private val adcPlain = adcSample()
    private val lzfsePlain = ByteArray(512) { 0x41 }

    // ------------------------------------------------------------ UDIF builder

    private class ChunkSpec(
        val type: Int,
        val csec: Long,
        val ccnt: Long,
        val data: ByteArray?,
    )

    private fun adcCompress(input: ByteArray, useMatch: Boolean): ByteArray {
        val out = ByteArrayOutputStream()
        var i = 0
        if (useMatch && input.size >= 12) {
            // one literal run of 6, then a short match copying those 6 again (n=6, dist=6)
            out.write(0x80 or (6 - 1))
            out.write(input, 0, 6)
            val n = 6
            val dist = 6
            out.write(((n - 3) shl 2) or (dist shr 8))
            out.write(dist and 0xFF)
            i = 12
            while (i < input.size) {
                val run = minOf(128, input.size - i)
                out.write(0x80 or (run - 1))
                out.write(input, i, run)
                i += run
            }
        } else {
            while (i < input.size) {
                val run = minOf(128, input.size - i)
                out.write(0x80 or (run - 1))
                out.write(input, i, run)
                i += run
            }
        }
        return out.toByteArray()
    }

    private fun buildImage(
        totalSectors: Long,
        specs: List<ChunkSpec>,
        lzfseData: ByteArray? = null,
        dataOffsetOverride: Long? = null,
    ): File {
        val data = ByteArrayOutputStream()
        val offsets = ArrayList<Long>()
        for (spec in specs) {
            offsets.add(data.size().toLong())
            if (spec.data != null) data.write(spec.data)
        }
        if (lzfseData != null) data.write(lzfseData)

        val mish = mishTable(0, totalSectors, specs, offsets, dataOffsetOverride)
        val root = NSDictionary()
        val resourceFork = NSDictionary()
        val blkx = NSArray()
        val entry = NSDictionary()
        entry.put("Name", "Donor")
        entry.put("ID", NSNumber(1L))
        entry.put("Data", NSData(mish))
        blkx.addObject(entry)
        resourceFork.put("blkx", blkx)
        root.put("resource-fork", resourceFork)
        val xml = com.dd.plist.PropertyListParser.saveAsXML(root).toByteArray()

        val file = File.createTempFile("scion-dmg-test", ".dmg")
        file.deleteOnExit()
        val full = ByteArrayOutputStream()
        full.write(data.toByteArray())
        full.write(xml)
        val koly = ByteBuffer.allocate(512).order(ByteOrder.BIG_ENDIAN)
        koly.put('k'.code.toByte()).put('o'.code.toByte()).put('l'.code.toByte()).put('y'.code.toByte())
        koly.putInt(4) // version
        koly.position(0x18)
        koly.putLong(0L) // data fork offset
        koly.putLong(data.size().toLong()) // data fork length
        koly.position(0xD8)
        koly.putLong(data.size().toLong()) // xml offset
        koly.putLong(xml.size.toLong()) // xml length
        koly.position(0x1EC)
        koly.putLong(totalSectors)
        full.write(koly.array())
        file.writeBytes(full.toByteArray())
        return file
    }

    private fun mishTable(startSector: Long, sectorCount: Long,
                          specs: List<ChunkSpec>, offsets: List<Long>,
                          dataOffsetOverride: Long? = null): ByteArray {
        val buffer = ByteBuffer.allocate(0xCC + (specs.size + 1) * 40)
            .order(ByteOrder.BIG_ENDIAN)
        buffer.put('m'.code.toByte()).put('i'.code.toByte())
        buffer.put('s'.code.toByte()).put('h'.code.toByte())
        buffer.putInt(4) // version
        buffer.putLong(startSector)
        buffer.putLong(sectorCount)
        buffer.putLong(dataOffsetOverride ?: 0L) // chunk coffs are absolute here
        buffer.position(0xC8)
        buffer.putInt(specs.size + 1) // + the LAST entry
        for ((index, spec) in specs.withIndex()) {
            buffer.putInt(spec.type)
            buffer.putInt(0) // comment
            buffer.putLong(spec.csec)
            buffer.putLong(spec.ccnt)
            buffer.putLong(offsets[index])
            buffer.putLong(spec.data?.size?.toLong() ?: 0L)
        }
        buffer.putInt(DmgChunks.LAST)
        buffer.putInt(0)
        buffer.putLong(0L)
        buffer.putLong(0L)
        buffer.putLong(0L)
        buffer.putLong(0L)
        return buffer.array()
    }

    private fun zlibCompress(input: ByteArray): ByteArray {
        val deflater = Deflater()
        deflater.setInput(input)
        deflater.finish()
        val out = ByteArrayOutputStream()
        val buffer = ByteArray(4096)
        while (!deflater.finished()) {
            val n = deflater.deflate(buffer)
            out.write(buffer, 0, n)
        }
        deflater.end()
        return out.toByteArray()
    }

    private fun adcSample(): ByteArray {
        val sample = ByteArray(512)
        for (i in sample.indices) sample[i] = ('0' + (i % 10)).code.toByte()
        return sample
    }

    private fun fullImage(): File {
        val zlibData = zlibCompress(zlibPlain)
        val adcData = adcCompress(adcPlain, useMatch = true)
        val lzfseData = ByteArray(64) { 0x5A } // fake compressed bytes, decoded by the stub
        val specs = listOf(
            ChunkSpec(DmgChunks.RAW, 0, 1, raw),
            ChunkSpec(DmgChunks.ZLIB, 1, 2, zlibData),
            ChunkSpec(DmgChunks.ZERO, 3, 1, null),
            ChunkSpec(DmgChunks.ADC, 4, 1, adcData),
            ChunkSpec(DmgChunks.LZFSE, 5, 1, lzfseData),
        )
        return buildImage(7, specs, lzfseData)
    }

    private fun stubDecoder(record: MutableList<Int>? = null): LzfseDecode =
        LzfseDecode { _, declared ->
            record?.add(declared)
            ByteArray(declared) { 0x41 }
        }

    // ------------------------------------------------------------------ tests

    @Test
    fun readsEveryChunkTypeAndHoles() {
        val image = fullImage()
        DmgReader(image, stubDecoder()).use { reader ->
            assertEquals(1, reader.partitions.size)
            val partition = reader.partitions[0]
            val whole = reader.read(partition, 0, 7 * 512)
            assertArrayEquals(raw, whole.copyOfRange(0, 512))
            assertArrayEquals(zlibPlain, whole.copyOfRange(512, 1536))
            for (i in 1536 until 2048) assertEquals(0, whole[i].toInt())
            assertArrayEquals(adcPlain, whole.copyOfRange(2048, 2560))
            assertArrayEquals(lzfsePlain, whole.copyOfRange(2560, 3072))
            for (i in 3072 until 3584) assertEquals(0, whole[i].toInt())
        }
    }

    @Test
    fun partialReadsCrossChunkBoundaries() {
        val image = fullImage()
        DmgReader(image, stubDecoder()).use { reader ->
            val partition = reader.partitions[0]
            val span = reader.read(partition, 400, 200) // raw tail + zlib head
            assertArrayEquals(raw.copyOfRange(400, 512), span.copyOfRange(0, 112))
            assertArrayEquals(zlibPlain.copyOfRange(0, 88), span.copyOfRange(112, 200))
        }
    }

    @Test
    fun outOfRangeReadFails() {
        val image = fullImage()
        DmgReader(image, stubDecoder()).use { reader ->
            val partition = reader.partitions[0]
            assertThrows(DmgException::class.java) {
                reader.read(partition, 7 * 512 - 100, 200)
            }
            assertThrows(DmgException::class.java) {
                reader.read(partition, -1, 10)
            }
        }
    }

    @Test
    fun lzfseChunkWithoutDecoderFailsClosed() {
        val image = fullImage()
        DmgReader(image, null).use { reader ->
            val partition = reader.partitions[0]
            val error = assertThrows(DmgException::class.java) {
                reader.read(partition, 5 * 512, 512)
            }
            assertTrue(error.message!!.contains("LZFSE"))
        }
    }

    @Test
    fun truncatedFileFails() {
        val image = File.createTempFile("scion-dmg-short", ".dmg")
        image.deleteOnExit()
        image.writeBytes(ByteArray(100))
        assertThrows(DmgException::class.java) { DmgReader(image, null) }
    }

    @Test
    fun badKolyMagicFails() {
        val image = fullImage()
        val bytes = image.readBytes()
        bytes[bytes.size - 512] = 'x'.code.toByte()
        image.writeBytes(bytes)
        assertThrows(DmgException::class.java) { DmgReader(image, null) }
    }

    @Test
    fun unsupportedChunkCompressionFails() {
        val specs = listOf(ChunkSpec(DmgChunks.BZIP2, 0, 1, ByteArray(16)))
        val image = buildImage(1, specs)
        DmgReader(image, null).use { reader ->
            val partition = reader.partitions[0]
            val error = assertThrows(DmgException::class.java) {
                reader.read(partition, 0, 512)
            }
            assertTrue(error.message!!.contains("non prise en charge"))
        }
    }

    @Test
    fun chunkBeyondFileFails() {
        val specs = listOf(ChunkSpec(DmgChunks.RAW, 0, 1, ByteArray(512)))
        val image = buildImage(1, specs, dataOffsetOverride = 1L shl 40)
        val error = assertThrows(DmgException::class.java) { DmgReader(image, null) }
        assertTrue(error.message!!.contains("hors du fichier") || error.message!!.contains("hors"))
    }

    @Test
    fun corruptedAdcMatchFails() {
        // a match whose distance exceeds the bytes produced so far
        val corrupt = byteArrayOf(
            0x04, 0x00, 0x0A, // short match: n=4, dist=10, but nothing was produced yet
        )
        val specs = listOf(ChunkSpec(DmgChunks.ADC, 0, 1, corrupt))
        val image = buildImage(1, specs)
        DmgReader(image, null).use { reader ->
            val partition = reader.partitions[0]
            assertThrows(DmgException::class.java) { reader.read(partition, 0, 512) }
        }
    }

    @Test
    fun corruptedZlibFails() {
        val specs = listOf(ChunkSpec(DmgChunks.ZLIB, 0, 1, byteArrayOf(0x78, 0x9C, 1, 2, 3)))
        val image = buildImage(1, specs)
        DmgReader(image, null).use { reader ->
            val partition = reader.partitions[0]
            assertThrows(DmgException::class.java) { reader.read(partition, 0, 512) }
        }
    }

    @Test
    fun streamingCopyMatchesRandomReads() {
        val image = fullImage()
        DmgReader(image, stubDecoder()).use { reader ->
            val partition = reader.partitions[0]
            val out = ByteArrayOutputStream()
            reader.copyTo(partition, 0, 7 * 512, out, sliceBytes = 1000)
            val expected = reader.read(partition, 0, 7 * 512)
            assertArrayEquals(expected, out.toByteArray())
        }
    }
}
