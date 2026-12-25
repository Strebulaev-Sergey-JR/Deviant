// Opens the conversation with one friend in Steam's chat, and calls them if asked to:
// (this file)(account, call). The chat takes a while to come up, so it is asked until it is there.
(function (account, call) {
    'use strict';
    var tries = 0;
    var timer = setInterval(function () {
        if (++tries > 90) clearInterval(timer);
        var app = window.g_FriendsUIApp;
        if (!app || !app.UIStore || !document.querySelector('.friendsListContainer .friend')) return;
        try {
            var where = app.GetDefaultBrowserContext();
            if (call) app.UIStore.ShowFriendChatDialogAndStartVoice(where, account);
            else app.UIStore.ShowFriendChatDialog(where, account, true, true);
        } catch (e) {
            return;
        }
        clearInterval(timer);
        document.documentElement.classList.add('dv-talking');
    }, 500);
})
