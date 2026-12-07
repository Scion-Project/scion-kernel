package org.scion.builder

import com.dd.plist.NSArray
import com.dd.plist.NSDictionary
import com.dd.plist.NSString
import com.dd.plist.PropertyListParser
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayOutputStream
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


    @Test
    fun acceptsBinaryPropertyLists() {
        val file = makeIpsw("16.5", "20F66", binaryPlist = true)
        try {
            val report = IpswInspector.inspect(file, file.length())
            assertEquals("16.5", report.productVersion)
            assertEquals("20F66", report.build)
            assertTrue(report.products.containsAll(IpswInspector.supportedProducts))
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
        binaryPlist: Boolean = false,
    ): File {
        val file = File.createTempFile("scion-profile-", ".ipsw")
        val productXml = products.joinToString("") { "<string>" + it + "</string>" }
        val xmlPlist = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>ProductVersion</key><string>${version}</string>
<key>ProductBuildVersion</key><string>${build}</string>
<key>SupportedProductTypes</key><array>${productXml}</array>
</dict></plist>"""
        val plistBytes = if (binaryPlist) {
            val root = NSDictionary()
            root.put("ProductVersion", version)
            root.put("ProductBuildVersion", build)
            val productArray = NSArray(products.size)
            products.forEachIndexed { index, product -> productArray.setValue(index, NSString(product)) }
            root.put("SupportedProductTypes", productArray)
            val output = ByteArrayOutputStream()
            PropertyListParser.saveAsBinary(root, output)
            output.toByteArray()
        } else {
            xmlPlist.toByteArray(Charsets.UTF_8)
        }
        ZipOutputStream(file.outputStream()).use { zip ->
            for (name in IpswInspector.requiredMembers) {
                if (name == omit) continue
                val bytes = if (name.endsWith(".plist")) plistBytes else byteArrayOf(1, 2, 3, 4)
                zip.putNextEntry(ZipEntry(name))
                zip.write(bytes)
                zip.closeEntry()
            }
        }
        return file
    }
}
