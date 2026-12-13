package org.scion.builder

import android.view.View
import android.content.Intent
import android.os.Bundle
import android.view.ViewGroup
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.TextView
import androidx.activity.ComponentActivity
import androidx.activity.result.contract.ActivityResultContracts
import androidx.lifecycle.ViewModelProvider

class MainActivity : ComponentActivity() {
    private lateinit var viewModel: BuilderViewModel
    private lateinit var chooseButton: Button
    private lateinit var extractButton: Button
    private lateinit var progressBar: ProgressBar
    private lateinit var status: TextView

    private val openDocument = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) {
            try {
                contentResolver.takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION)
            } catch (_: SecurityException) {
                // Some document providers grant a temporary read permission only; import starts immediately.
            }
            viewModel.inspect(uri)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        viewModel = ViewModelProvider(this)[BuilderViewModel::class.java]
        buildLayout()
        viewModel.state.observe(this) { state ->
            chooseButton.isEnabled = !state.busy
            extractButton.isEnabled = state.canExtract && !state.busy
            progressBar.visibility = if (state.busy) View.VISIBLE else View.GONE
            progressBar.progress = state.progress
            status.text = state.message
        }
    }

    private fun buildLayout() {
        val padding = (24 * resources.displayMetrics.density).toInt()
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(padding, padding, padding, padding)
        }
        val title = TextView(this).apply {
            text = "Scion IPSW Builder"
            textSize = 26f
        }
        val description = TextView(this).apply {
            text = "Prévalidation locale du profil iOS 16.5 (20F66), iPhone10,3 / iPhone10,6. " +
                "L'IPSW reste sur l'appareil ; la copie et l'inspection sont effectuées sans charger l'archive en RAM."
            textSize = 16f
        }
        chooseButton = Button(this).apply {
            text = "Choisir un IPSW"
            setOnClickListener { openDocument.launch(arrayOf("*/*")) }
        }
        extractButton = Button(this).apply {
            text = "Extraire les payloads"
            isEnabled = false
            setOnClickListener { viewModel.extractPayloads() }
        }
        progressBar = ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal).apply {
            max = 100
            visibility = View.GONE
        }
        status = TextView(this).apply {
            textSize = 14f
            setTextIsSelectable(true)
        }
        root.addView(title, matchWrap())
        root.addView(description, matchWrap())
        root.addView(chooseButton, matchWrap())
        root.addView(extractButton, matchWrap())
        root.addView(progressBar, matchWrap())
        root.addView(status, matchWrap())
        setContentView(root)
    }

    private fun matchWrap() = LinearLayout.LayoutParams(
        ViewGroup.LayoutParams.MATCH_PARENT,
        ViewGroup.LayoutParams.WRAP_CONTENT,
    ).apply {
        bottomMargin = (16 * resources.displayMetrics.density).toInt()
    }
}
