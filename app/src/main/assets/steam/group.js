// Opens one group in Steam's chat by its name: (this file)(name). The chat takes a while to come up,
// so the list is looked through until the group is in it.
(function (name) {
    'use strict';
    var tries = 0;
    var timer = setInterval(function () {
        if (++tries > 90) clearInterval(timer);
        var groups = document.querySelectorAll('.friendsListContainer .ChatRoomListGroupItem');
        for (var i = 0; i < groups.length; i++) {
            var parts = groups[i].querySelectorAll('*');
            for (var j = 0; j < parts.length; j++) {
                if (parts[j].textContent.trim() !== name) continue;
                clearInterval(timer);
                groups[i].click();
                return;
            }
        }
    }, 500);
})
