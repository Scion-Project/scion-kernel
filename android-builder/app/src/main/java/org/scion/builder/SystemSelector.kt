package org.scion.builder

/**
 * Choose the part of the Darwin root filesystem that goes into the in-memory
 * system image. Faithful Kotlin port of sysimage/select-system.py: same rule
 * tables, same order of tests, same output shape (a manifest of every chosen
 * entry and the list of regular files to extract), fed by the APFS census
 * (one line per entry: path, d_type, mode in octal, uid, gid, size) instead of
 * a 7z technical listing.
 *
 * The whole root is 7.9 GB and the phone has about 4 GB of RAM for everything,
 * so: programs, libraries and their data outside the framework directories are
 * taken whole; from the frameworks only what a program may open at run time
 * and is not huge; the applications without their media; machine-learning
 * models, other languages' localizations, media and shader libraries are left
 * out, except the few files Apple's own code aborts without, named one by one.
 */
object SystemSelector {

    /** One line of the APFS census manifest. */
    data class Entry(
        val path: String,
        val dType: Int,
        val mode: Int,
        val uid: Int,
        val gid: Int,
        val size: Long,
        val linkTarget: String = "",
    )

    /** One chosen entry: where it goes in the image, and where it came from. */
    data class Selected(
        val path: String,
        val mode: Int,
        val uid: Int,
        val gid: Int,
        val linkTarget: String,
        val regular: Boolean,
        val sourcePath: String,
    )

    data class Selection(
        val entries: List<Selected>,
        val manifest: String,
        val files: String,
        val fileCount: Int,
        val totalBytes: Long,
    )

    class CensusException(message: String) : Exception(message)

    // ------------------------------------------------------------- constants
    // (mirrors of select-system.py; keep both lists in step)

    private val WHOLE = arrayOf(
        "usr/libexec/", "usr/sbin/", "usr/bin/", "usr/lib/", "usr/share/", "sbin/", "bin/",
        "private/etc/", "System/Library/", "Applications/", "Library/",
    )
    private val SKIP_SYSTEM_LIBRARY = listOf(
        "LinguisticData", "PreinstalledAssetsV2", "NanoTimeKit", "Audio",
        "Assistant", "AccessibilityBundles",
        "VideoProcessors", "ScreenReader", "Photos", "Carrier Bundles", "NanoPreferenceBundles",
        "ImagingNetworks", "ProductDocuments", "AppPlaceholders", "UserNotifications",
        "Caches",
    )
    private val FRAMEWORKS = arrayOf(
        "System/Library/Frameworks/", "System/Library/PrivateFrameworks/",
    )
    private const val SMALL = 4L shl 20
    private val SKIP_EXT = arrayOf(
        ".weights", ".weights_nonane", ".metallib", ".mov", ".pcm", ".scnz", ".espresso.net",
        ".espresso.shape", ".caf", ".m4a", ".aiff", ".mp4", ".heic", ".wav", ".art", ".scube",
        ".ds", ".dat", ".bin",
    )
    private const val MAX_METALLIB = 2L shl 20
    private val KEEP_METALLIB = setOf(
        "System/Library/Frameworks/QuartzCore.framework/default.metallib",
        "System/Library/PrivateFrameworks/AppleCVAPhoto.framework/Resources/cvadepth-iOS.metallib",
        "System/Library/Frameworks/MetalPerformanceShaders.framework/Frameworks/MPSCore.framework/default.metallib",
        "System/Library/Frameworks/MetalPerformanceShaders.framework/Frameworks/MPSImage.framework/default.metallib",
        "System/Library/PrivateFrameworks/VectorKit.framework/default.metallib",
    )
    private val KEEP_MODELS = listOf(
        "spotlight_l2", "spotlight_l2_mail", "spotlight_l2_recency_mail",
    ).map { "System/Library/PrivateFrameworks/SpotlightServices.framework/$it.mlmodelc/" }
    private val KEEP_DAEMONS = setOf(
        "System/Library/PrivateFrameworks/PassKitCore.framework/passd",
        "System/Library/PrivateFrameworks/IDS.framework/identityservicesd.app/identityservicesd",
    )
    private const val MAX_PLUGIN = 32L shl 20
    private val PLUGIN_EXECUTABLE = Regex("""/PlugIns/([^/]+)\.appex/\1$""")
    private val DATA_FRAMEWORKS = listOf(
        "PrivateFrameworks/TextInputUI", "Frameworks/CoreEmoji", "PrivateFrameworks/CoreEmoji",
        "Frameworks/CFNetwork", "PrivateFrameworks/CFNetwork",
    ).map { "System/Library/$it.framework/" }
    private val SKIP_APP_EXT = arrayOf(
        ".mov", ".mp4", ".m4a", ".caf", ".wav", ".heic", ".aiff", ".metallib", ".scnz", ".usdz",
    )
    private const val MAX_ASSET_CATALOG = 4L shl 20
    private const val MAX_FONT = 25L shl 20
    private val TRIMMED_FONTS = setOf(
        "System/Library/Fonts/CoreAddition/AppleColorEmoji-160px.ttc",
        "System/Library/Fonts/LanguageSupport/PingFang.ttc",
    )
    private const val MAX_STRING_TABLE = 16L shl 20
    private const val STAGED_APPS = "private/var/staged_system_apps/"
    private val ALL_PICTURES = arrayOf("System/Library/PrivateFrameworks/ProgressUI.framework/")
    private val BIG_CATALOGS = arrayOf("System/Library/PrivateFrameworks/SFSymbols.framework/")
    private const val HEALTH = "System/Library/Health/"
    private val SKIP_PREFIX: List<String> = listOf(
        "usr/share/tokenizer/", "usr/share/firmware/", "usr/share/mecabra/",
        "usr/standalone/", "Library/Audio/", "Library/Ringtones/",
        HEALTH + "Assets/FitnessUIAssets.bundle/",
    ) + SKIP_SYSTEM_LIBRARY.map { "System/Library/$it/" }
    private val KEEP_SKIPPED: List<String> = listOf(
        "System/Library/LinguisticData/RequiredAssets_en.bundle/", "Library/Ringtones/",
    ) + listOf("GameController_DB1", "LanguageDetectorAssets", "CoreLocationConfig").map {
        "System/Library/PreinstalledAssetsV2/RequiredByOs/com_apple_MobileAsset_$it/"
    }
    private const val BIG_PROGRAM = 10L shl 20
    private val BIG_KEEP = setOf("usr/libexec/locationd")
    private val AUDIO = arrayOf(
        "Library/Audio/Plug-Ins/", "Library/Audio/Tunings/D22/", "Library/Audio/Tunings/Generic/",
        "System/Library/Audio/UISounds/",
    )
    private val SKIP_AUDIO = arrayOf("System/Library/Audio/UISounds/nano/")
    private val KEEP_LANG = setOf("en", "Base", "English", "en_US", "en_GB")

    // mode type bits (Python's stat module)
    private const val S_IFMT = 0o170000
    private const val S_IFREG = 0o100000
    private const val S_IFDIR = 0o040000
    private const val S_IFLNK = 0o120000

    // APFS d_type values from the census
    private const val DT_DIR = 4
    private const val DT_REG = 8
    private const val DT_LNK = 10

    private val LPROJ_IN = Regex("""/([^/]+)\.lproj/""")
    private val LPROJ_END = Regex("""/([^/]+)\.lproj$""")

    // ------------------------------------------------------------- parsing

    /** Parse a census manifest as the JNI bridge writes it: one entry per line,
     *  "path d_type mode(octal) uid gid size [link target]", paths absolute.
     *  The link target column is optional (census of a volume with symlinks
     *  followed); without it symlinks keep an empty target. */
    fun parseCensus(text: String): List<Entry> {
        val out = ArrayList<Entry>(1 shl 16)
        for (raw in text.split('\n')) {
            val line = raw.trimEnd('\r')
            if (line.isEmpty()) continue
            val f = line.split('\t')
            if (f.size !in 6..7) throw CensusException("Ligne de census invalide : " + line.take(80))
            val path = f[0].removePrefix("/")
            if (path.isEmpty()) continue // the volume root itself
            val dType = f[1].toIntOrNull() ?: throw CensusException("d_type invalide : $line")
            val mode = f[2].toIntOrNull(8) ?: throw CensusException("mode invalide : $line")
            val uid = f[3].toIntOrNull() ?: throw CensusException("uid invalide : $line")
            val gid = f[4].toIntOrNull() ?: throw CensusException("gid invalide : $line")
            val size = f[5].toLongOrNull() ?: throw CensusException("taille invalide : $line")
            out.add(Entry(path, dType, mode, uid, gid, size, if (f.size == 7) f[6] else ""))
        }
        return out
    }

    // ------------------------------------------------------------- selection

    private fun wantedFile(path: String, size: Long): Boolean {
        val lproj = LPROJ_IN.find(path)?.groupValues?.get(1)
        if (lproj != null && lproj !in KEEP_LANG) return false
        val lower = path.lowercase()
        if (AUDIO.any(path::startsWith)) {
            return SKIP_AUDIO.none(path::startsWith) && !path.contains(".espresso.")
        }
        if (KEEP_SKIPPED.any(path::startsWith)) return true
        if (SKIP_PREFIX.any(path::startsWith)) return false
        if (path.startsWith("System/Library/Fonts/")) {
            return size <= MAX_FONT || path in TRIMMED_FONTS
        }
        if (ALL_PICTURES.any(path::startsWith) && lower.endsWith(".png")) return true
        if (path.startsWith("usr/libexec/") || path.startsWith("usr/sbin/")) {
            return size <= BIG_PROGRAM || path in BIG_KEEP
        }
        if (path.startsWith("Applications/") || path.startsWith(HEALTH)) {
            return SKIP_APP_EXT.none(lower::endsWith) && !path.contains(".mlmodelc/")
        }
        if (FRAMEWORKS.any(path::startsWith)) {
            if (path in KEEP_METALLIB || (path.endsWith(".metallib") && size <= MAX_METALLIB)) return true
            if (KEEP_MODELS.any(path::startsWith) || path in KEEP_DAEMONS) return true
            if (PLUGIN_EXECUTABLE.containsMatchIn(path)) return size <= MAX_PLUGIN
            if (Regex("""/(XPCServices|Support|Helpers)/""").containsMatchIn(path)) {
                return size <= 32L shl 20 &&
                    !lower.endsWith(".png") && !lower.endsWith(".car") &&
                    !lower.endsWith(".loctable") && !lower.endsWith(".caml")
            }
            if (lower.endsWith(".car")) {
                return size <= MAX_ASSET_CATALOG || BIG_CATALOGS.any(path::startsWith)
            }
            if (lower.endsWith(".loctable")) return size <= MAX_STRING_TABLE
            if (DATA_FRAMEWORKS.any(path::startsWith) && (lower.endsWith(".dat") || lower.endsWith(".bin"))) {
                return size <= SMALL
            }
            return size <= SMALL && SKIP_EXT.none(lower::endsWith) && !path.contains(".mlmodelc/")
        }
        return WHOLE.any(path::startsWith)
    }

    fun select(census: List<Entry>): Selection {
        data class Meta(val mode: Int, val uid: Int, val gid: Int, val target: String, val size: Long)

        val meta = LinkedHashMap<String, Meta>()
        val source = HashMap<String, String>()
        for (e in census) {
            var path = e.path
            if (path.startsWith(STAGED_APPS)) {
                source["Applications/" + path.substring(STAGED_APPS.length)] = path
                path = "Applications/" + path.substring(STAGED_APPS.length)
            } else if (path.startsWith("private/var/")) {
                continue
            }
            meta[path] = Meta(e.mode, e.uid, e.gid, e.linkTarget, e.size)
        }

        val chosen = HashSet<String>()
        for ((path, m) in meta) {
            val kind = m.mode and S_IFMT
            val keep = when {
                kind == S_IFREG -> wantedFile(path, m.size)
                kind == S_IFLNK -> "/" !in path ||
                    (WHOLE.any(path::startsWith) &&
                        (SKIP_PREFIX.none(path::startsWith) || KEEP_SKIPPED.any(path::startsWith)))
                kind == S_IFDIR -> {
                    val lproj = LPROJ_END.find(path)?.groupValues?.get(1)
                    "/" !in path || path in setOf(
                        "private/var", "private/tmp", "private/etc",
                        "private/preboot", "private/xarts", "private",
                    ) || (lproj != null && lproj in KEEP_LANG &&
                        ((WHOLE.any(path::startsWith) && SKIP_PREFIX.none(path::startsWith)) ||
                            (AUDIO.any(path::startsWith) && SKIP_AUDIO.none(path::startsWith))))
                }
                else -> false
            }
            if (keep) chosen.add(path)
        }
        // every directory on the way to something chosen
        for (path in chosen.toList()) {
            var p = path
            while ('/' in p) {
                p = p.substringBeforeLast('/')
                chosen.add(p)
            }
        }

        val lines = ArrayList<Selected>()
        var total = 0L
        var count = 0
        val manifest = StringBuilder()
        val files = StringBuilder()
        for (path in chosen.sorted()) {
            val m = meta[path] ?: continue
            val kind = m.mode and S_IFMT
            val target = if (kind == S_IFLNK) m.target else ""
            manifest.append(m.mode.toString(8)).append('\t').append(m.uid).append('\t')
                .append(m.gid).append('\t').append(path).append('\t').append(target).append('\n')
            if (kind == S_IFREG) {
                val src = source[path] ?: path
                files.append(src).append('\n')
                total += m.size
                count++
                lines.add(Selected(path, m.mode, m.uid, m.gid, target, true, src))
            } else {
                lines.add(Selected(path, m.mode, m.uid, m.gid, target, false, source[path] ?: path))
            }
        }
        return Selection(lines, manifest.toString(), files.toString(), count, total)
    }

    /**
     * Skeleton of the data volume, faithful port of sysimage/mkvarskel.py: the
     * directories and symbolic links of the /private/var template that init
     * re-creates at every boot. The staged applications and the mobile assets
     * of the template are left out; a few directories that daemons expect but
     * only a running Darwin creates are added at the end.
     */
    fun varSkeleton(census: List<Entry>): String {
        val skip = arrayOf(STAGED_APPS.removeSuffix("/"), "private/var/MobileAsset/")
        val extra = arrayOf(
            arrayOf("/private/var/db/uuidtext", 0o755, 272, 272),                      // logd
            arrayOf("/private/var/db/diagnostics/timesync", 0o755, 272, 272),
            arrayOf("/private/var/containers", 0o755, 0, 0),                           // containermanagerd
            arrayOf("/private/var/containers/Data", 0o755, 0, 0),
            arrayOf("/private/var/containers/Shared", 0o755, 0, 0),
            arrayOf("/private/var/containers/Bundle", 0o755, 0, 0),
            arrayOf("/private/var/mobile/Containers", 0o755, 501, 501),
            arrayOf("/private/var/mobile/Containers/Data", 0o755, 501, 501),
            arrayOf("/private/var/mobile/Containers/Shared", 0o755, 501, 501),
            arrayOf("/private/var/mobile/Library/Caches", 0o755, 501, 501),
            arrayOf("/private/var/mobile/Library/Preferences", 0o755, 501, 501),
            arrayOf("/private/var/mobile/Library/Logs", 0o755, 501, 501),
            arrayOf("/private/var/root/Library/Caches", 0o700, 0, 0),
            arrayOf("/private/var/root/Library/Preferences", 0o700, 0, 0),
            arrayOf("/private/var/root/Library/Logs", 0o700, 0, 0),
        )
        val dirs = LinkedHashMap<String, Triple<Int, Int, Int>>()
        val links = ArrayList<Pair<String, String>>()
        for (e in census) {
            if (!e.path.startsWith("private/var")) continue
            if (skip.any(e.path::startsWith)) continue
            val kind = e.mode and S_IFMT
            if (kind == S_IFDIR) {
                dirs["/" + e.path] = Triple(e.mode and 0o7777, e.uid, e.gid)
            } else if (kind == S_IFLNK) {
                links.add(Pair(e.linkTarget, "/" + e.path))
            }
        }
        for (row in extra) {
            val path = row[0] as String
            if (!dirs.containsKey(path)) {
                dirs[path] = Triple(row[1] as Int, row[2] as Int, row[3] as Int)
            }
        }
        dirs.remove("/private/var")        // the mount point itself: init sets it up
        val out = StringBuilder()
        for (path in dirs.keys.sorted()) {
            val (mode, uid, gid) = dirs[path]!!
            out.append("d\t").append(mode.toString(8)).append('\t').append(uid)
                .append('\t').append(gid).append('\t').append(path).append('\n')
        }
        for ((target, path) in links) {
            out.append("l\t").append(target).append('\t').append(path).append('\n')
        }
        // the time zone database is on the system volume
        out.append("l\t/usr/share/zoneinfo\t/private/var/db/timezone/zoneinfo\n")
        return out.toString()
    }
}}
