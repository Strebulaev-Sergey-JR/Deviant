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
import android.view.Gravity
import android.view.View
import android.view.inputmethod.EditorInfo
import android.widget.Button
import android.widget.EditText
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import android.window.OnBackInvokedCallback
import android.window.OnBackInvokedDispatcher
import app.gamedeck.stores.Store
import app.gamedeck.local.LocalLibrary
import app.gamedeck.stores.StoreAccounts
import app.gamedeck.stores.StoreSignInActivity

class SignInActivity : Activity() {
    private var shownUrl: String? = null

    /** Whether the password or the Steam Guard code is asked for, from where "back" leads to the code. */
    private var awayFromQr = false
    private var backToQr: OnBackInvokedCallback? = null

    override fun attachBaseContext(base: Context) = super.attachBaseContext(Language.wrap(base))

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        Look.apply(this)
        steam = savedInstanceState?.getBoolean(STEAM) ?: intent.getBooleanExtra(STEAM, false)
        // It was here before, and what was typed into it is about to be put back.
        if (savedInstanceState != null && (steam || SessionStore(this).saved())) build()
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putBoolean(STEAM, steam)
    }

    /** Whether Steam's sign-in has been chosen, among the stores'. */
    private var steam = false

    /** The first screen: which store to begin with. */
    private fun choose() {
        if (findViewById<View>(R.id.store_choice) != null) return Updater.bind(this, view(R.id.update))
        setContentView(R.layout.store_choice)
        holdBack(false)
        view<TextView>(R.id.language).apply {
            text = Language.spoken(context)
            contentDescription = "${getString(R.string.language)}: $text"
            setOnClickListener { Language.choose(this@SignInActivity) }
        }
        val rows = Rows(view(R.id.choice_rows))
        rows.group()
        rows.action(Store.STEAM.icon, R.string.store_name_steam) {
            steam = true
            SignIn.attach(this, ::render)
        }
        for ((store, name) in listOf(Store.EPIC to R.string.store_name_epic, Store.GOG to R.string.store_name_gog)) {
            rows.action(store.icon, name) { startActivityForResult(StoreSignInActivity.intent(this, store), STORE_SIGN_IN) }
        }
        // Games from the player's own files need no account.
        rows.action(R.drawable.ic_library, R.string.store_name_local) {
            LocalLibrary.choose(this)
            shell()
        }.asWideAsSigns()
        Updater.bind(this, view(R.id.update))
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        if (requestCode == STORE_SIGN_IN && resultCode == RESULT_OK) shell()
    }

    private fun shell() {
        SignIn.detach()
        startActivity(Intent(this, ShellActivity::class.java))
        finish()
    }

    /** Away from Steam's sign-in: back to the app of the other stores, or to the choice of one. */
    private fun leaveSteam() {
        SignIn.detach()
        steam = false
        if (StoreAccounts.any(this) || LocalLibrary.open(this)) shell() else choose()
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

    private fun arrange(config: Configuration) {
        val card = view<LinearLayout>(R.id.qr_card)
        arrangeSignIn(view(R.id.sign_in_root), card, view(R.id.form), config.isPortrait)
        // One under the other the code and the other ways are higher than a phone on its side.
        val beside = !config.isPortrait && config.screenWidthDp >= WIDE
        card.orientation = if (beside) LinearLayout.HORIZONTAL else LinearLayout.VERTICAL
        card.gravity = if (beside) Gravity.CENTER_VERTICAL else Gravity.CENTER_HORIZONTAL
        view<View>(R.id.qr_ways).run {
            (layoutParams as LinearLayout.LayoutParams).marginStart = if (beside) card.px(12) else 0
            requestLayout()
        }
        // Where the card stays high it starts under the language button, which is in that corner.
        if (!config.isPortrait && !beside) (card.layoutParams as LinearLayout.LayoutParams).topMargin = card.px(48)
    }

    private fun holdBack(on: Boolean) {
        awayFromQr = on
        // Back from the code leads to the choice of stores, where that is where one came from.
        val held = on || steam
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU || held == (backToQr != null)) return
        backToQr = if (held) {
            OnBackInvokedCallback { back() }.also {
                onBackInvokedDispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, it)
            }
        } else {
            backToQr?.let(onBackInvokedDispatcher::unregisterOnBackInvokedCallback)
            null
        }
    }

    private fun back() = if (awayFromQr) SignIn.showQr() else leaveSteam()

    @Deprecated("Only called below Android 13")
    override fun onBackPressed() {
        if (awayFromQr || steam) back() else super.onBackPressed()
    }

    override fun onStart() {
        super.onStart()
        when {
            steam || SignIn.session != null || SessionStore(this).saved() -> {
                SignIn.attach(this, ::render)
                if (built) Updater.bind(this, view(R.id.update))
            }
            StoreAccounts.any(this) || LocalLibrary.open(this) -> shell()
            else -> choose()
        }
    }

    override fun onStop() {
        findViewById<View>(R.id.update)?.let { Updater.unbind(view(R.id.update)) }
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

    companion object {
        /** Opens at Steam's sign-in, without the choice of stores. */
        const val STEAM = "steam"
        private const val STORE_SIGN_IN = 7

        /** From this width in dp the sideways screen has room for three columns. */
        private const val WIDE = 840

        private const val STEAM_APP = "com.valvesoftware.android.steam.community"

        /** Of the shape Steam takes for a challenge, for while there is no code to show yet. */
        private const val ANY_CHALLENGE = "https://s.team/q/1/0"
    }
}
