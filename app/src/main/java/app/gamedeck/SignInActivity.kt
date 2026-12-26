package app.gamedeck

import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.content.res.Configuration
import android.graphics.drawable.BitmapDrawable
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.view.View
import android.view.inputmethod.EditorInfo
import android.widget.Button
import android.widget.EditText
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import android.window.OnBackInvokedCallback
import android.window.OnBackInvokedDispatcher

class SignInActivity : Activity() {
    private var shownUrl: String? = null

    /** Whether the password or the Steam Guard code is asked for, from where "back" leads to the code. */
    private var awayFromQr = false
    private var backToQr: OnBackInvokedCallback? = null

    override fun attachBaseContext(base: Context) = super.attachBaseContext(Language.wrap(base))

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        Look.apply(this)
        // It was here before, and what was typed into it is about to be put back.
        if (savedInstanceState != null) build()
    }

    /** Built only once it is known that nobody is signed in: until then the screen is as empty as the one it makes way for. */
    private val built get() = findViewById<View>(R.id.sign_in_root) != null

    private fun build() {
        setContentView(R.layout.activity_sign_in)
        arrange(resources.configuration)
        view<Button>(R.id.use_password).setOnClickListener { SignIn.showPassword() }
        view<Button>(R.id.open_scanner).setOnClickListener { openScanner() }
        view<Button>(R.id.password_back).setOnClickListener { SignIn.showQr() }
        view<Button>(R.id.guard_back).setOnClickListener { SignIn.showQr() }
        view<Button>(R.id.password_submit).setOnClickListener { submitPassword() }
        view<Button>(R.id.code_submit).setOnClickListener { submitCode() }
        view<TextView>(R.id.language).apply {
            text = Language.spoken(context)
            contentDescription = "${getString(R.string.language)}: $text"
            setOnClickListener { Language.choose(this@SignInActivity) }
        }
        // Android gives password fields a typewriter font, which looks foreign next to the other fields.
        view<EditText>(R.id.password).typeface = view<EditText>(R.id.account_name).typeface
        onDone(R.id.password) { submitPassword() }
        onDone(R.id.code) { submitCode() }
        Updater.bind(this, view(R.id.update))
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        if (built) arrange(newConfig)
    }

    private fun arrange(config: Configuration) = arrangeSignIn(
        view<LinearLayout>(R.id.sign_in_root), view(R.id.qr_card), view(R.id.form), config.isPortrait,
    )

    private fun holdBack(on: Boolean) {
        awayFromQr = on
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU || on == (backToQr != null)) return
        backToQr = if (on) {
            OnBackInvokedCallback { SignIn.showQr() }.also {
                onBackInvokedDispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, it)
            }
        } else {
            backToQr?.let(onBackInvokedDispatcher::unregisterOnBackInvokedCallback)
            null
        }
    }

    @Deprecated("Only called below Android 13")
    override fun onBackPressed() {
        if (awayFromQr) SignIn.showQr() else super.onBackPressed()
    }

    override fun onStart() {
        super.onStart()
        SignIn.attach(this, ::render)
        if (built) Updater.bind(this, view(R.id.update))
    }

    override fun onStop() {
        if (built) Updater.unbind(view(R.id.update))
        SignIn.detach()
        super.onStop()
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) goFullscreen()
    }

    private fun render(state: SignInState) {
        if (state is SignInState.SignedIn) {
            SignIn.detach()
            startActivity(Intent(this, ShellActivity::class.java))
            finish()
            return
        }
        if (!built) build()
        holdBack(state is SignInState.Password || state is SignInState.Guard)
        show(R.id.qr_card, state is SignInState.Qr || state is SignInState.Loading)
        show(R.id.intro, state is SignInState.Qr || state is SignInState.Loading)
        show(R.id.password_panel, state is SignInState.Password)
        show(R.id.guard_panel, state is SignInState.Guard)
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
                view<Button>(R.id.password_submit).busy(state.busy)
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
                view<Button>(R.id.code_submit).busy(state.busy)
                message(R.id.guard_message, if (state.busy) R.string.status_connecting else state.message)
            }
            is SignInState.SignedIn -> Unit
        }
    }

    private fun Button.busy(on: Boolean) {
        isEnabled = !on
        alpha = if (on) 0.45f else 1f
    }

    private fun showQr(url: String?) {
        show(R.id.qr_placeholder, url.isNullOrEmpty())
        if (url == shownUrl) return
        shownUrl = url
        view<ImageView>(R.id.qr).setImageDrawable(
            if (url.isNullOrEmpty()) null else BitmapDrawable(resources, qrBitmap(url)).apply { isFilterBitmap = false },
        )
    }

    /**
     * The Steam app answers a challenge link by opening its own scanner under a warning, never by
     * approving the sign-in, so the link is only the way to that scanner.
     */
    private fun openScanner() {
        val link = shownUrl.takeUnless { it.isNullOrEmpty() } ?: ANY_CHALLENGE
        try {
            startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(link)).setPackage(STEAM_APP))
        } catch (e: ActivityNotFoundException) {
            val store = Uri.parse("https://play.google.com/store/apps/details?id=$STEAM_APP")
            runCatching { startActivity(Intent(Intent.ACTION_VIEW, store)) }
        }
    }

    private fun submitPassword() = SignIn.submitPassword(
        view<EditText>(R.id.account_name).text.toString(),
        view<EditText>(R.id.password).text.toString(),
    )

    private fun submitCode() = SignIn.submitCode(view<EditText>(R.id.code).text.toString())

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

    private companion object {
        const val STEAM_APP = "com.valvesoftware.android.steam.community"

        /** Of the shape Steam takes for a challenge, for while there is no code to show yet. */
        const val ANY_CHALLENGE = "https://s.team/q/1/0"
    }
}
