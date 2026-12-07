package org.scion.builder

import android.app.Application
import android.net.Uri
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.LiveData
import androidx.lifecycle.MutableLiveData
import java.io.File
import java.util.concurrent.Executors

data class BuilderUiState(
    val busy: Boolean = false,
    val progress: Int = 0,
    val message: String = "Sélectionne un IPSW iOS 16.5 (20F66) pour commencer.",
)

class BuilderViewModel(application: Application) : AndroidViewModel(application) {
    private val executor = Executors.newSingleThreadExecutor()
    private val mutableState = MutableLiveData(BuilderUiState())
    val state: LiveData<BuilderUiState> = mutableState

    fun inspect(uri: Uri) {
        mutableState.postValue(BuilderUiState(true, 0, "Préparation de l'espace de travail…"))
        executor.execute {
            try {
                val file = WorkspaceImporter(getApplication()).copyIntoWorkspace(uri) { copied, total ->
                    val percent = ((copied * 100L) / total).toInt().coerceIn(0, 100)
                    mutableState.postValue(
                        BuilderUiState(true, percent, "Copie locale : " + percent + "%")
                    )
                }
                val report = IpswInspector.inspect(file)
                val hash = File(file.parentFile, "donor.ipsw.sha256").readText().trim()
                val lines = listOf(
                    "IPSW compatible",
                    "Profil : " + report.profile,
                    "iOS " + report.productVersion + " (" + report.build + ")",
                    "Produits : " + report.products.sorted().joinToString(", "),
                    "Taille : " + report.archiveBytes + " octets",
                    "SHA-256 : " + hash,
                    "Membres requis : " + report.members.size + " / " + IpswInspector.requiredMembers.size,
                    "Fichier conservé dans l'espace privé de Scion.",
                    "La génération des images APFS n'est pas encore intégrée.",
                )
                mutableState.postValue(BuilderUiState(false, 100, lines.joinToString("\n")))
            } catch (error: Exception) {
                mutableState.postValue(
                    BuilderUiState(false, 0, "Échec : " + (error.message ?: error.javaClass.simpleName))
                )
            }
        }
    }

    override fun onCleared() {
        executor.shutdownNow()
        super.onCleared()
    }
}
