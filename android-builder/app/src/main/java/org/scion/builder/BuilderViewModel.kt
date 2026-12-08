package org.scion.builder

import android.app.Application
import android.net.Uri
import android.os.StatFs
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.LiveData
import androidx.lifecycle.MutableLiveData
import java.io.File
import java.util.concurrent.Executors

data class BuilderUiState(
    val busy: Boolean = false,
    val progress: Int = 0,
    val message: String = "Sélectionne un IPSW iOS 16.5 (20F66) pour commencer.",
    val canExtract: Boolean = false,
)

class BuilderViewModel(application: Application) : AndroidViewModel(application) {
    private val executor = Executors.newSingleThreadExecutor()
    private val mutableState = MutableLiveData(BuilderUiState())
    val state: LiveData<BuilderUiState> = mutableState
    private var validatedIpsw: File? = null

    fun inspect(uri: Uri) {
        validatedIpsw = null
        mutableState.postValue(BuilderUiState(true, 0, "Préparation de l'espace de travail…"))
        executor.execute {
            try {
                val file = WorkspaceImporter(getApplication()).copyIntoWorkspace(uri) { copied, total ->
                    val percent = ((copied * 100L) / total).toInt().coerceIn(0, 100)
                    mutableState.postValue(BuilderUiState(true, percent, "Copie locale : " + percent + "%"))
                }
                val report = IpswInspector.inspect(file)
                val hash = File(file.parentFile, "donor.ipsw.sha256").readText().trim()
                validatedIpsw = file
                val lines = listOf(
                    "IPSW compatible",
                    "Profil : " + report.profile,
                    "iOS " + report.productVersion + " (" + report.build + ")",
                    "Produits : " + report.products.sorted().joinToString(", "),
                    "Taille : " + report.archiveBytes + " octets",
                    "SHA-256 : " + hash,
                    "Membres requis : " + report.members.size + " / " + IpswInspector.requiredMembers.size,
                    "Fichier conservé dans l'espace privé de Scion.",
                    "Étape suivante : extraire les payloads IPSW.",
                )
                mutableState.postValue(BuilderUiState(false, 100, lines.joinToString("\n"), true))
            } catch (error: Exception) {
                mutableState.postValue(
                    BuilderUiState(false, 0, "Échec : " + (error.message ?: error.javaClass.simpleName))
                )
            }
        }
    }

    fun extractPayloads() {
        val source = validatedIpsw
            ?: run {
                mutableState.postValue(BuilderUiState(false, 0, "Importe et valide un IPSW avant l'extraction."))
                return
            }
        mutableState.postValue(BuilderUiState(true, 0, "Vérification de l'espace et extraction des payloads…", true))
        executor.execute {
            try {
                val workspace = source.parentFile ?: throw IllegalStateException("Espace de travail introuvable.")
                val available = StatFs(workspace.absolutePath).availableBytes
                val result = IpswPayloadExtractor.extract(source, workspace, available) { done, total ->
                    val percent = if (total <= 0L) 100 else ((done * 100L) / total).toInt().coerceIn(0, 100)
                    mutableState.postValue(
                        BuilderUiState(true, percent, "Extraction locale : " + percent + "%", true)
                    )
                }
                val lines = listOf(
                    "Extraction terminée",
                    "Répertoire : " + result.directory.absolutePath,
                    "Payloads : " + result.files.size,
                    "Taille extraite : " + result.totalBytes + " octets",
                    *result.files.map { it.name + " — " + it.length() + " octets" }.toTypedArray(),
                    "Les images APFS et la décompression LZBITMAP ne sont pas encore générées.",
                )
                mutableState.postValue(BuilderUiState(false, 100, lines.joinToString("\n"), true))
            } catch (error: Exception) {
                mutableState.postValue(
                    BuilderUiState(false, 0, "Échec extraction : " + (error.message ?: error.javaClass.simpleName), true)
                )
            }
        }
    }

    override fun onCleared() {
        executor.shutdownNow()
        super.onCleared()
    }
}
