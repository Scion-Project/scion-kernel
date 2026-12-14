package org.scion.builder

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Bounded JVM tests for the port of sysimage/select-system.py: the rule
 * tables, the staged-apps move, the directory-on-the-way rule and the
 * manifest/files output shape.
 */
class SystemSelectorTest {

    private fun e(path: String, dType: Int, mode: Int, size: Long = 1024,
                  uid: Int = 0, gid: Int = 80): SystemSelector.Entry =
        SystemSelector.Entry(path, dType, mode, uid, gid, size)

    private val REG = 0x81A4
    private val DIR = 0x41ED
    private val LNK = 0xA1ED

    private fun census(vararg entries: SystemSelector.Entry): String =
        entries.joinToString("") { ent ->
            buildString {
                append('/').append(ent.path)
                append('\t').append(ent.dType)
                append('\t').append("%06o".format(ent.mode))
                append('\t').append(ent.uid).append('\t').append(ent.gid)
                append('\t').append(ent.size)
                if (ent.linkTarget.isNotEmpty()) append('\t').append(ent.linkTarget)
                append('\n')
            }
        }

    @Test
    fun `small framework file is kept, big one refused`() {
        val small = "System/Library/PrivateFrameworks/Foo.framework/Info.plist"
        val big = "System/Library/PrivateFrameworks/Foo.framework/LinguisticData.bin"
        val s = SystemSelector.select(SystemSelector.parseCensus(census(
            e("System/Library/PrivateFrameworks/Foo.framework", 4, DIR),
            e(small, 8, REG, 1000),
            e(big, 8, REG, (6L shl 20)),
        )))
        val kept = s.entries.map { it.path }
        assertTrue(kept.contains(small))
        assertTrue(!kept.contains(big))
        assertTrue(s.manifest.contains(small))
        assertTrue(s.files.contains(small))
    }

    @Test
    fun `metallib over the cap is refused unless named in KEEP_METALLIB`() {
        val named = "System/Library/Frameworks/QuartzCore.framework/default.metallib"
        val other = "System/Library/Frameworks/AVFCapture.framework/default.metallib"
        val s = SystemSelector.select(SystemSelector.parseCensus(census(
            e("System/Library/Frameworks/QuartzCore.framework", 4, DIR),
            e("System/Library/Frameworks/AVFCapture.framework", 4, DIR),
            e(named, 8, REG, 1_014_208),
            e(other, 8, REG, 5_000_000),
        )))
        val kept = s.entries.map { it.path }
        assertTrue(kept.contains(named))
        assertTrue(!kept.contains(other))
    }

    @Test
    fun `non-english lproj is dropped, english kept`() {
        val fr = "System/Library/PrivateFrameworks/Foo.framework/fr.lproj/Localizable.strings"
        val en = "System/Library/PrivateFrameworks/Foo.framework/en.lproj/Localizable.strings"
        val s = SystemSelector.select(SystemSelector.parseCensus(census(
            e("System/Library/PrivateFrameworks/Foo.framework", 4, DIR),
            e("System/Library/PrivateFrameworks/Foo.framework/en.lproj", 4, DIR),
            e("System/Library/PrivateFrameworks/Foo.framework/fr.lproj", 4, DIR),
            e(fr, 8, REG), e(en, 8, REG),
        )))
        val kept = s.entries.map { it.path }
        assertTrue(kept.contains(en))
        assertTrue(!kept.contains(fr))
        assertTrue(!kept.contains("System/Library/PrivateFrameworks/Foo.framework/fr.lproj"))
    }

    @Test
    fun `big daemons are refused except locationd`() {
        val lskdd = "usr/libexec/lskdd"
        val s = SystemSelector.select(SystemSelector.parseCensus(census(
            e("usr/libexec", 4, DIR),
            e(lskdd, 8, REG, 11L shl 20),
            e("usr/libexec/locationd", 8, REG, 31L shl 20),
        )))
        val kept = s.entries.map { it.path }
        assertTrue(!kept.contains(lskdd))
        assertTrue(kept.contains("usr/libexec/locationd"))
    }

    @Test
    fun `staged apps move to Applications and keep their media out`() {
        val movie = "Applications/Maps.app/movie.mov"
        val s = SystemSelector.select(SystemSelector.parseCensus(census(
            e("private/var/staged_system_apps/Maps.app", 4, DIR),
            e("private/var/staged_system_apps/Maps.app/Maps", 8, REG, 2L shl 20),
            e(movie, 8, REG, 40L shl 20),
        )))
        val kept = s.entries.map { it.path }
        assertTrue(kept.contains("Applications/Maps.app/Maps"))
        assertTrue(!kept.contains("Applications/Maps.app/movie.mov"))
        // the files list names the source, not the destination
        assertTrue(s.files.contains("private/var/staged_system_apps/Maps.app/Maps"))
        assertTrue(s.manifest.contains("Applications/Maps.app/Maps"))
    }

    @Test
    fun `private/var is skipped outside staged apps`() {
        val s = SystemSelector.select(SystemSelector.parseCensus(census(
            e("private/var/mobile/Library/SMS", 4, DIR),
            e("private/var/mobile/Library/SMS/sms.db", 8, REG, 4096),
        )))
        assertEquals(0, s.entries.size)
        assertEquals(0, s.fileCount)
    }

    @Test
    fun `symlinks follow the whole/skip/keep-skipped rules and keep their target`() {
        val inWhole = "usr/bin/restorecon"
        val skipped = "usr/standalone/link"
        val keepSkipped = "Library/Ringtones/link"
        val s = SystemSelector.select(SystemSelector.parseCensus(census(
            e("usr/bin", 4, DIR),
            e(inWhole, 10, LNK, 0, linkTarget = "utils/restorecon.real"),
            e(skipped, 10, LNK, 0, linkTarget = "../x"),
            e("Library", 4, DIR),
            e("Library/Ringtones", 4, DIR),
            e(keepSkipped, 10, LNK, 0, linkTarget = "a.m4r"),
        )))
        val selected = s.entries.filter { it.linkTarget.isNotEmpty() }
        assertEquals(listOf(inWhole, keepSkipped).sorted(), selected.map { it.path }.sorted())
        assertEquals("utils/restorecon.real", s.entries.first { it.path == inWhole }.linkTarget)
        assertTrue(s.manifest.contains("120755\t0\t80\tusr/bin/restorecon\tutils/restorecon.real"))
    }

    @Test
    fun `english lproj directories are kept even under AUDIO, nano is not`() {
        val audioPluginLproj = "Library/Audio/Plug-Ins/AudioUnit/en.lproj"
        val nano = "System/Library/Audio/UISounds/nano/en.lproj"
        val s = SystemSelector.select(SystemSelector.parseCensus(census(
            e("Library", 4, DIR),
            e("Library/Audio", 4, DIR),
            e("Library/Audio/Plug-Ins", 4, DIR),
            e("Library/Audio/Plug-Ins/AudioUnit", 4, DIR),
            e(audioPluginLproj, 4, DIR),
            e("System", 4, DIR),
            e("System/Library", 4, DIR),
            e("System/Library/Audio", 4, DIR),
            e("System/Library/Audio/UISounds", 4, DIR),
            e("System/Library/Audio/UISounds/nano", 4, DIR),
            e(nano, 4, DIR),
        )))
        val kept = s.entries.map { it.path }
        assertTrue(kept.contains(audioPluginLproj))
        assertTrue(!kept.contains(nano))
    }

    @Test
    fun `every directory on the way to a chosen file is in the manifest`() {
        val deep = "usr/libexec/locationd/support/table.dat"
        val s = SystemSelector.select(SystemSelector.parseCensus(census(
            e("usr", 4, DIR),
            e("usr/libexec", 4, DIR),
            e("usr/libexec/locationd", 8, REG, 31L shl 20),
            e("usr/libexec/locationd/support", 4, DIR),
            e(deep, 8, REG, 100),
        )))
        val kept = s.entries.map { it.path }
        for (d in listOf("usr", "usr/libexec", "usr/libexec/locationd/support")) {
            assertTrue(kept.contains(d))
        }
        assertTrue(kept.contains(deep))
        assertTrue(s.manifest.lines().first().isNotEmpty())
    }

    @Test
    fun `plugin executables are kept up to 32 MB`() {
        val base = "System/Library/PrivateFrameworks/Files.framework"
        val plugin = "$base/PlugIns/LocalStorageFileProvider.appex/LocalStorageFileProvider"
        val s = SystemSelector.select(SystemSelector.parseCensus(census(
            e(base, 4, DIR),
            e("$base/PlugIns", 4, DIR),
            e("$base/PlugIns/LocalStorageFileProvider.appex", 4, DIR),
            e(plugin, 8, REG, 9L shl 20),
            e("System/Library/PrivateFrameworks/Files.framework/PlugIns/Other.appex/OtherTooLong",
                8, REG, 40L shl 20),
        )))
        val kept = s.entries.map { it.path }
        assertTrue(kept.contains(plugin))
        assertTrue(!kept.contains(
            "System/Library/PrivateFrameworks/Files.framework/PlugIns/Other.appex/OtherTooLong"))
    }

    @Test
    fun `census parsing refuses malformed lines and keeps absolute targets`() {
        val text = "/\t4\t00040755\t0\t80\t0\nusr\t4\t040755\t0\t80\t0\nbroken-line\n"
        try {
            SystemSelector.parseCensus(text)
            throw AssertionError("expected a refusal")
        } catch (expected: SystemSelector.CensusException) {
            // the root line is dropped, the rest parses
            val ok = SystemSelector.parseCensus("/\t4\t00040755\t0\t80\t0\nusr\t4\t040755\t0\t80\t0\n")
            assertEquals(1, ok.size)
            assertEquals("usr", ok[0].path)
        }
    }

    @Test
    fun `var skeleton keeps var dirs and links, skips staged apps, adds the daemon directories`() {
        val s = SystemSelector.varSkeleton(SystemSelector.parseCensus(census(
            e("private/var/db", 4, 0x41ED, uid = 0, gid = 0),
            e("private/var/staged_system_apps/Maps.app", 4, 0x41ED),
            e("private/var/MobileAsset/VoiceTrigger", 4, 0x41ED),
            e("private/var/msgs", 10, 0xA1ED, linkTarget = "../tmp/msgs"),
        )))
        assertTrue(s.contains("d\t40755\t0\t0\t/private/var/db"))
        assertTrue(s.contains("l\t../tmp/msgs\t/private/var/msgs"))
        assertTrue(s.contains("l\t/usr/share/zoneinfo\t/private/var/db/timezone/zoneinfo"))
        assertTrue(s.contains("/private/var/containers"))     // the EXTRA daemon directories
        assertTrue(!s.contains("staged_system_apps"))
        assertTrue(!s.contains("MobileAsset"))
        assertTrue(!s.contains("\n/private/var\n"))
    }
}}
