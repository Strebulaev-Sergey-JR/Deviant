package app.gamedeck

import android.app.Activity
import android.app.AlertDialog
import android.graphics.drawable.BitmapDrawable
import android.os.Build
import android.os.Bundle
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.inputmethod.EditorInfo
import android.widget.Button
import android.widget.EditText
import android.widget.ImageView
import android.widget.TextView

class SignInActivity : Activity() {
    private var shownUrl: String? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_sign_in)
        view<Button>(R.id.use_password).setOnClickListener { SignIn.showPassword() }
        view<Button>(R.id.password_back).setOnClickListener { SignIn.showQr() }
        view<Button>(R.id.guard_back).setOnClickListener { SignIn.showQr() }
        view<Button>(R.id.password_submit).setOnClickListener { submitPassword() }
        view<Button>(R.id.code_submit).setOnClickListener { submitCode() }
        view<Button>(R.id.sign_out).setOnClickListener { confirmSignOut() }
        view<Button>(R.id.update).setOnClickListener { update() }
        onDone(R.id.password) { submitPassword() }
        onDone(R.id.code) { submitCode() }
    }

    override fun onStart() {
        super.onStart()
        SignIn.attach(this, ::render)
        showUpdateButton(R.string.update, enabled = true)
        Updater.check(this) { show(R.id.update, it) }
    }

    override fun onStop() {
        SignIn.detach()
        super.onStop()
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) goFullscreen()
    }

    private fun goFullscreen() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            window.setDecorFitsSystemWindows(false)
            window.insetsController?.apply {
                systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
                hide(WindowInsets.Type.systemBars())
            }
        } else {
            @Suppress("DEPRECATION")
            window.decorView.systemUiVisibility = View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
                View.SYSTEM_UI_FLAG_FULLSCREEN or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
                View.SYSTEM_UI_FLAG_LAYOUT_STABLE or View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN or
                View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
        }
    }

    private fun render(state: SignInState) {
        show(R.id.qr_card, state is SignInState.Qr || state is SignInState.Loading)
        show(R.id.intro, state is SignInState.Qr || state is SignInState.Loading)
        show(R.id.password_panel, state is SignInState.Password)
        show(R.id.guard_panel, state is SignInState.Guard)
        show(R.id.signed_in_panel, state is SignInState.SignedIn)
        if (state !is SignInState.Password) view<EditText>(R.id.password).text.clear()
        if (state !is SignInState.Guard) view<EditText>(R.id.code).text.clear()

        when (state) {
            is SignInState.Loading -> Unit
            is SignInState.Qr -> {
                showQr(state.url)
                message(
                    R.id.status,
                    state.message ?: when {
                        state.scanned -> R.string.status_approve
                        state.url == null -> R.string.status_connecting
                        else -> R.string.status_scan
                    },
                )
            }
            is SignInState.Password -> {
                view<Button>(R.id.password_submit).isEnabled = !state.busy
                message(R.id.password_message, if (state.busy) R.string.status_connecting else state.message)
            }
            is SignInState.Guard -> {
                view<TextView>(R.id.guard_hint).setText(
                    when {
                        state.approveInApp && state.codeType != null -> R.string.guard_approve_or_code
                        state.approveInApp -> R.string.guard_approve
                        state.codeType != null -> R.string.guard_code
                        else -> R.string.status_connecting
                    },
                )
                show(R.id.code, state.codeType != null)
                show(R.id.code_submit, state.codeType != null)
                view<Button>(R.id.code_submit).isEnabled = !state.busy
                message(R.id.guard_message, if (state.busy) R.string.status_connecting else state.message)
            }
            is SignInState.SignedIn -> {
                view<TextView>(R.id.account).text = getString(R.string.signed_in_as, state.account)
                message(R.id.saved_warning, if (state.saved) null else R.string.error_not_saved)
            }
        }
    }

    private fun showQr(url: String?) {
        show(R.id.qr_placeholder, url.isNullOrEmpty())
        if (url == shownUrl) return
        shownUrl = url
        view<ImageView>(R.id.qr).setImageDrawable(
            if (url.isNullOrEmpty()) null else BitmapDrawable(resources, qrBitmap(url)).apply { isFilterBitmap = false },
        )
    }

    private fun update() {
        showUpdateButton(R.string.updating, enabled = false)
        Updater.install(this) { showUpdateButton(R.string.update, enabled = true) }
    }

    private fun showUpdateButton(text: Int, enabled: Boolean) {
        view<Button>(R.id.update).setText(text)
        view<Button>(R.id.update).isEnabled = enabled
    }

    private fun submitPassword() = SignIn.submitPassword(
        view<EditText>(R.id.account_name).text.toString(),
        view<EditText>(R.id.password).text.toString(),
    )

    private fun submitCode() = SignIn.submitCode(view<EditText>(R.id.code).text.toString())

    private fun confirmSignOut() {
        AlertDialog.Builder(this)
            .setMessage(R.string.sign_out_question)
            .setPositiveButton(R.string.sign_out) { _, _ -> SignIn.signOut() }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun onDone(id: Int, action: () -> Unit) {
        view<EditText>(id).setOnEditorActionListener { _, actionId, _ ->
            if (actionId == EditorInfo.IME_ACTION_DONE) action()
            false
        }
    }

    private fun message(id: Int, text: Int?) {
        val target = view<TextView>(id)
        target.visibility = if (text == null) View.GONE else View.VISIBLE
        if (text != null) target.setText(text)
    }

    private fun show(id: Int, visible: Boolean) {
        view<View>(id).visibility = if (visible) View.VISIBLE else View.GONE
    }

    private fun <T : View> view(id: Int): T = findViewById(id)
}
