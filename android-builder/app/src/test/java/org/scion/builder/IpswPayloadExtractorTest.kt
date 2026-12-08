package org.scion.builder

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

class IpswPayloadExtractorTest {
    @Test
    fun extractsOnlyWhitelistedMembersAndVerifiesBytes() {
        val root = createTempDir(prefix = "scion-extract-")
        try {
            val archive = File(root, "donor.ipsw")
            ZipOutputStream(archive.outputStream()).use { zip ->
                IpswPayloadExtractor.payloadMembers.forEachIndexed { index, name ->
                    zip.putNextEntry(ZipEntry(name))
                    zip.write(ByteArray(32 + index) { (it + index).toByte() })
                    zip.closeEntry()
                }
                zip.putNextEntry(ZipEntry("../../outside.txt"))
                zip.write("must-not-extract".toByteArray())
                zip.closeEntry()
            }
            val result = IpswPayloadExtractor.extract(
                archive,
                File(root, "workspace"),
                availableBytes = 1024 * 1024,
                reserveBytes = 0,
            )
            assertEquals(4, result.files.size)
            assertEquals(32 + 33 + 34 + 35, result.totalBytes)
            assertTrue(result.files.all { it.isFile && it.parentFile == result.directory })
            assertTrue(!File(root, "outside.txt").exists())
            assertEquals("096-04088-077.dmg", result.files.first().name)
        } finally {
            root.deleteRecursively()
        }
    }

    @Test(expected = IpswExtractionException::class)
    fun refusesInsufficientFreeSpaceBeforeWriting() {
        val root = createTempDir(prefix = "scion-space-")
        try {
            val archive = File(root, "donor.ipsw")
            ZipOutputStream(archive.outputStream()).use { zip ->
                IpswPayloadExtractor.payloadMembers.forEach { name ->
                    zip.putNextEntry(ZipEntry(name))
                    zip.write(byteArrayOf(1, 2, 3))
                    zip.closeEntry()
                }
            }
            IpswPayloadExtractor.extract(archive, File(root, "workspace"), 100, reserveBytes = 101)
        } finally {
            root.deleteRecursively()
        }
    }

    @Test(expected = IpswExtractionException::class)
    fun rejectsMissingPayloadMember() {
        val root = createTempDir(prefix = "scion-missing-")
        try {
            val archive = File(root, "donor.ipsw")
            ZipOutputStream(archive.outputStream()).use { zip ->
                IpswPayloadExtractor.payloadMembers.dropLast(1).forEach { name ->
                    zip.putNextEntry(ZipEntry(name))
                    zip.write(byteArrayOf(1, 2, 3))
                    zip.closeEntry()
                }
            }
            IpswPayloadExtractor.extract(archive, File(root, "workspace"), 1024 * 1024, reserveBytes = 0)
        } finally {
            root.deleteRecursively()
        }
    }
}
