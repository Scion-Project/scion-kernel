package org.scion.builder

import com.dd.plist.NSArray
import com.dd.plist.NSDictionary
import com.dd.plist.PropertyListParser
import java.io.ByteArrayOutputStream
import java.io.File
import java.util.zip.ZipEntry
import java.util.zip.ZipFile

data class IpswReport(
    val profile: String,
    val productVersion: String,
    val build: String,
    val products: Set<String>,
    val archiveBytes: Long,
    val members: Map<String, Long>,
)

class IpswInspectionException(message: String, cause: Throwable? = null) : Exception(message, cause)

object IpswInspector {
    const val EXPECTED_IPSW_BYTES = 6_165_698_198L
    const val MAX_PLIST_BYTES = 32L * 1024L * 1024L
    const val PROFILE_ID = "ios-16.5-20F66-iphone10,3-iphone10,6"

    val supportedProducts = setOf("iPhone10,3", "iPhone10,6")
    val requiredMembers = listOf(
        "BuildManifest.plist",
        "Restore.plist",
        "096-04088-077.dmg",
        "096-04666-078.dmg",
        "096-03536-083.dmg",
        "Firmware/all_flash/DeviceTree.d22ap.im4p",
    )

    fun inspect(file: File): IpswReport = inspect(file, EXPECTED_IPSW_BYTES)

    internal fun inspect(file: File, expectedSize: Long): IpswReport {
        if (!file.isFile || !file.canRead()) {
            throw IpswInspectionException("Le fichier IPSW est absent ou illisible.")
        }
        if (file.length() != expectedSize) {
            throw IpswInspectionException(
                "Taille IPSW incorrecte : " + file.length() + " octets ; attendu : " + expectedSize + "."
            )
        }

        try {
            ZipFile(file).use { zip ->
                val counts = HashMap<String, Int>()
                val entries = zip.entries()
                while (entries.hasMoreElements()) {
                    val entry = entries.nextElement()
                    counts[entry.name] = (counts[entry.name] ?: 0) + 1
                }
                val invalid = requiredMembers.filter { counts[it] != 1 }
                if (invalid.isNotEmpty()) {
                    throw IpswInspectionException(
                        "Membres IPSW absents ou dupliqués : " + invalid.joinToString(", ")
                    )
                }

                val sizes = LinkedHashMap<String, Long>()
                for (name in requiredMembers) {
                    val entry = zip.getEntry(name)
                        ?: throw IpswInspectionException("Membre manquant : " + name)
                    if (entry.isDirectory || entry.size <= 0L) {
                        throw IpswInspectionException("Membre vide ou invalide : " + name)
                    }
                    sizes[name] = entry.size
                }

                val manifest = readPlist(zip, zip.getEntry("BuildManifest.plist"))
                val restore = readPlist(zip, zip.getEntry("Restore.plist"))
                val versions = setOfNotNull(
                    plistString(manifest, "ProductVersion"),
                    plistString(restore, "ProductVersion"),
                )
                val builds = setOfNotNull(
                    plistString(manifest, "ProductBuildVersion"),
                    plistString(restore, "ProductBuildVersion"),
                )
                if (versions.size != 1 || builds.size != 1) {
                    throw IpswInspectionException("BuildManifest.plist et Restore.plist ne concordent pas.")
                }

                val products = plistProducts(manifest) + plistProducts(restore)
                val version = versions.single()
                val build = builds.single()
                if (version != "16.5") {
                    throw IpswInspectionException("Version iOS non prise en charge : " + version + " (attendu : 16.5).")
                }
                if (build != "20F66") {
                    throw IpswInspectionException("Build iOS non pris en charge : " + build + " (attendu : 20F66).")
                }
                val missingProducts = supportedProducts - products
                if (missingProducts.isNotEmpty()) {
                    throw IpswInspectionException(
                        "Types de produits absents : " + missingProducts.sorted().joinToString(", ")
                    )
                }

                return IpswReport(PROFILE_ID, version, build, products, file.length(), sizes)
            }
        } catch (error: IpswInspectionException) {
            throw error
        } catch (error: Exception) {
            throw IpswInspectionException(
                "Archive IPSW ZIP64 ou plist invalide : " + (error.message ?: "erreur inconnue"),
                error,
            )
        }
    }

    private fun readPlist(zip: ZipFile, entry: ZipEntry?): NSDictionary {
        if (entry == null || entry.size <= 0L || entry.size > MAX_PLIST_BYTES) {
            throw IpswInspectionException("Plist absent ou taille hors limites.")
        }
        val bytes = zip.getInputStream(entry).use { input ->
            val output = ByteArrayOutputStream()
            val buffer = ByteArray(64 * 1024)
            var total = 0L
            while (true) {
                val count = input.read(buffer)
                if (count < 0) break
                total += count.toLong()
                if (total > MAX_PLIST_BYTES) {
                    throw IpswInspectionException("Plist supérieur à 32 Mio.")
                }
                output.write(buffer, 0, count)
            }
            output.toByteArray()
        }
        return PropertyListParser.parse(bytes) as? NSDictionary
            ?: throw IpswInspectionException("La racine du plist n'est pas un dictionnaire.")
    }

    private fun plistString(dict: NSDictionary, key: String): String? =
        dict.objectForKey(key)?.toString()?.takeIf { it.isNotBlank() }

    private fun plistProducts(dict: NSDictionary): Set<String> {
        val products = linkedSetOf<String>()
        val supported = dict.objectForKey("SupportedProductTypes") as? NSArray
        supported?.getArray()?.forEach { products.add(it.toString()) }
        val identities = dict.objectForKey("BuildIdentities") as? NSArray
        identities?.getArray()?.forEach { identity ->
            val info = (identity as? NSDictionary)?.objectForKey("Info") as? NSDictionary
            if (info != null) plistString(info, "ProductType")?.let(products::add)
        }
        return products
    }
}
