package org.scion.builder

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

class IpswInspectorTest {
    @Test
    fun acceptsTheExactSupportedSyntheticProfile() {
        val file = makeIpsw("16.5", "20F66")
        try {
            val report = IpswInspector.inspect(file, file.length())
            assertEquals(IpswInspector.PROFILE_ID, report.profile)
            assertEquals("16.5", report.productVersion)
            assertEquals("20F66", report.build)
            assertTrue(report.products.containsAll(IpswInspector.supportedProducts))
            assertEquals(IpswInspector.requiredMembers.size, report.members.size)
        } finally {
            file.delete()
        }
    }

    @Test(expected = IpswInspectionException::class)
    fun rejectsAnUnknownBuild() {
        val file = makeIpsw("16.5", "20F67")
        try {
            IpswInspector.inspect(file, file.length())
        } finally {
            file.delete()
        }
    }

    @Test(expected = IpswInspectionException::class)
    fun rejectsAnUnknownVersion() {
        val file = makeIpsw("16.6", "20F66")
        try {
            IpswInspector.inspect(file, file.length())
        } finally {
            file.delete()
        }
    }

    @Test(expected = IpswInspectionException::class)
    fun rejectsAMissingRequiredMember() {
        val file = makeIpsw("16.5", "20F66", omit = "096-03536-083.dmg")
        try {
            IpswInspector.inspect(file, file.length())
        } finally {
            file.delete()
        }
    }


    @Test(expected = IpswInspectionException::class)
    fun rejectsAnUnknownProductType() {
        val file = makeIpsw("16.5", "20F66", products = listOf("iPhone10,3", "iPhone10,4"))
        try {
            IpswInspector.inspect(file, file.length())
        } finally {
            file.delete()
        }
    }

    @Test(expected = IpswInspectionException::class)
    fun rejectsAnUnexpectedArchiveSize() {
        val file = makeIpsw("16.5", "20F66")
        try {
            IpswInspector.inspect(file, file.length() + 1L)
        } finally {
            file.delete()
        }
    }

    private fun makeIpsw(
        version: String,
        build: String,
        omit: String? = null,
        products: List<String> = listOf("iPhone10,3", "iPhone10,6"),
    ): File {
        val file = File.createTempFile("scion-profile-", ".ipsw")
        val productXml = products.joinToString("") { "<string>" + it + "</string>" }
        val plist = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>ProductVersion</key><string>${version}</string>
<key>ProductBuildVersion</key><string>${build}</string>
<key>SupportedProductTypes</key><array>${productXml}</array>
</dict></plist>"""
        ZipOutputStream(file.outputStream()).use { zip ->
            for (name in IpswInspector.requiredMembers) {
                if (name == omit) continue
                val bytes = if (name.endsWith(".plist")) plist.toByteArray(Charsets.UTF_8) else byteArrayOf(1, 2, 3, 4)
                zip.putNextEntry(ZipEntry(name))
                zip.write(bytes)
                zip.closeEntry()
            }
        }
        return file
    }
}
