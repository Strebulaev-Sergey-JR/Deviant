// Opens Steam's public pages as a phone would, dressed as the app dresses them, takes pictures and
// fails if a page is wider than the screen, has words that cannot be read or empty room at its ends.
// The chat and the pages of a signed-in player need an account, so stand-ins built of the same parts
// are used for them, and checked the same way.
// Usage: node look.js RESULTS_FOLDER
const fs = require('fs');
const path = require('path');
const { chromium, devices } = require('playwright');

const results = process.argv[2];
const assets = path.join(__dirname, '../../app/src/main/assets/steam');
const colors = {
    bg: '#0d111a', card: '#182030', high: '#253046', edge: '#2c384e', text: '#f4f7fb',
    muted: '#a0acbf', accent: '#3ddc84', 'on-accent': '#04160c', soft: 'rgba(61,220,132,0.16)',
};
const config = { colors, shell: true, css: fs.readFileSync(path.join(assets, 'skin.css'), 'utf8') };
const script = `(${fs.readFileSync(path.join(assets, 'skin.js'), 'utf8')})(${JSON.stringify(config)})`;

// The same keeping inside the screen that the app does.
const fit = fs.readFileSync(path.join(assets, 'fit.js'), 'utf8');

const STORE = 'https://store.steampowered.com';
const COMMUNITY = 'https://steamcommunity.com';
const PAGES = {
    store: `${STORE}/`,
    home: `${COMMUNITY}/`,
    cart: `${STORE}/cart/`,
    app: `${STORE}/app/620/`,
    search: `${STORE}/search/?term=portal`,
    wishlist: `${STORE}/wishlist/profiles/76561197960287930/`,
    profile: `${COMMUNITY}/id/robinwalker/`,
    hub: `${COMMUNITY}/app/620`,
    discussions: `${COMMUNITY}/app/620/discussions/`,
    market: `${COMMUNITY}/market/`,
    login: `${STORE}/login/`,
    points: `${STORE}/points/shop`,
    charts: `${STORE}/charts/`,
    news: `${STORE}/news/`,
    recommended: `${STORE}/recommended/`,
    workshop: `${COMMUNITY}/workshop/`,
    forum: `${COMMUNITY}/discussions/`,
    item: `${COMMUNITY}/market/listings/440/Mann%20Co.%20Supply%20Crate%20Key`,
    badges: `${COMMUNITY}/id/robinwalker/badges/`,
    screenshots: `${COMMUNITY}/id/robinwalker/screenshots/`,
    groups: `${COMMUNITY}/groups/steamuniverse`,
    support: 'https://help.steampowered.com/en/',
    grouplist: `${COMMUNITY}/id/robinwalker/groups/`,
    inventory: `${COMMUNITY}/id/robinwalker/inventory/`,
};

const CHAT = `<!doctype html><meta name="viewport" content="width=device-width"><style>
body { margin: 0; color: #ccc } .chat_main_flex { display: flex; height: 100vh } .friendsListContainer { width: 180px }
.chat_area { flex: 1; min-width: 300px } .friend { padding: 8px 12px } </style>
<div class="friendsui-container"><div class="chat_main fullheight singlewindow"><div class="chat_main_flex displayRow">
<div class="friendsListContainer"><div class="friendlist"><div class="friend">Friend one</div><div class="friend">Friend two</div></div></div>
<div class="singleWindowDivider"></div><div class="chat_area"><div class="chatDialogs"><div class="chatWindow">
<div class="chatBody">A conversation</div><div class="chatEntry"><form><textarea>Message</textarea></form></div></div></div></div>
</div></div></div>`;

// The pages only a signed-in player sees: stand-ins of the same parts, with Steam's own sheets.
const SHEET = 'https://community.akamai.steamstatic.com/public';
const SHOP_SHEET = 'https://store.akamai.steamstatic.com/public';
const stand = (sheets, body) => `<!doctype html><html class="responsive"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width">${sheets.map((s) => `<link rel="stylesheet" href="${s}">`).join('')}
<style>div.page_content { width: auto } body { margin: 0 }</style></head>
<body>${body}</body></html>`;
const FRIENDS_SHEETS = [`${SHEET}/shared/css/shared_global.css`, `${SHEET}/shared/css/shared_responsive.css`, `${SHEET}/css/globalv2.css`, `${SHEET}/css/friendsv2.css`];
// One group of the player's own list, with what may be done with it.
const group = (name) => `<div class="group_block invite_row"><div class="invite_row_left invite_row_content">
    <div class="group_block_medium"><div class="avatarMedium"><img width="64" height="64" alt=""></div></div>
    <div class="group_block_details"><div class="ellipsis groupTitle"><a class="linkTitle" href="#">${name}</a></div>
    <div class="memberRow"><a class="groupMemberStat linkStandard" href="#">151 Members</a><span><span class="infoBreak">&nbsp;|&nbsp;</span>
    <span class="groupMemberStat membersOnline">62 Online</span></span></div></div></div>
    <div class="actions"><a class="linkStandard" href="#">Invite friends</a><a class="linkStandard" href="#">Leave group</a></div></div>`;
const ECONOMY = [`${SHEET}/shared/css/shared_global.css`, `${SHEET}/css/globalv2.css`, `${SHEET}/css/skin_1/economy.css`];
const MARKET = [...ECONOMY, `${SHEET}/css/skin_1/economy_market.css`];
// Items of a trade or an inventory; every one must be seen.
const items = (count) => '<div class="itemHolder"><div class="item" data-must style="background:#456;width:96px;height:96px"></div></div>'.repeat(count);
// One of Steam's windows over the page, placed and sized as for a wide screen.
const modal = (id, body) => `<div class="newmodal" id="${id}" style="position:fixed;left:150px;top:420px;width:650px">
    <div class="newmodal_header_border"><div class="newmodal_header"><div class="title_text" data-must>Confirm what you pay</div></div></div>
    <div class="newmodal_content_border"><div class="newmodal_content">${body}</div></div></div>`;
// The stand-ins where money or things change hands, looked at on the narrowest common phone.
const MONEY = ['inventory', 'tradeoffer', 'sellitem', 'buyorder', 'listings', 'history'];
const STANDS = {
    listings: [`${COMMUNITY}/market/mylistings`, stand(MARKET,
        `<div class="my_listing_section"><div class="market_listing_row market_recent_listing_row">
        <img class="market_listing_item_img" width="38" height="38" alt="">
        <div class="market_listing_right_cell market_listing_edit_buttons placeholder"></div>
        <div class="market_listing_right_cell market_listing_my_price"><span class="market_listing_price" data-must>817,10 USD (710,53 USD)</span></div>
        <div class="market_listing_right_cell market_listing_listed_date can_combine">20 Dec</div>
        <div class="market_listing_item_name_block"><span class="market_listing_item_name" data-must>An item with quite a long name of its very own</span><br>
        <span class="market_listing_game_name">Steam</span></div>
        <div class="market_listing_right_cell market_listing_edit_buttons actual_content"><a class="item_market_action_button item_market_action_button_green" href="#" data-must>
        <span class="item_market_action_button_contents">Remove</span></a></div></div></div>`)],
    preferences: [`${STORE}/account/preferences`, stand([`${SHOP_SHEET}/shared/css/shared_global.css`, `${SHOP_SHEET}/css/v6/account.css`],
        `<div class="page_content account_preferences"><div class="account_header_line">Store preferences</div>
        <div class="account_setting_block"><div class="account_setting_sub_block_1-2"><div class="account_manage_label">Steam Wallet: 710,53 USD</div>
        <a class="account_manage_link" href="#">Add funds</a></div><div class="account_setting_sub_block_2-3">Country of the store <span class="help_tooltip">?</span></div></div>
        <label><input type="checkbox"> Hide games I have already seen</label></div>`)],
    profile: [`${COMMUNITY}/id/someone/`, stand([`${SHEET}/shared/css/shared_global.css`, `${SHEET}/css/skin_1/profilev2.css`],
        `<div class="profile_page"><div class="profile_header_actions">
        <a id="btn_add_friend" class="btn_profile_action btn_medium" href="javascript:AddFriend()" style="background:linear-gradient(#69c,#468)"><span>Add Friend</span></a>
        <a id="bare" class="btn_profile_action btn_medium" href="javascript:AddFriend( true )"><span>Accept the invitation</span></a></div>
        <div class="responsive_status_info"><div class="profile_in_game persona offline"><div class="profile_in_game_header">Currently Offline</div>
        <div class="profile_in_game_name">Last Online 2 days ago</div></div></div>
        <div class="recent_games"><div class="profile_recentgame_header profile_leftcol_header"><h2>Recent Activity</h2>
        <div class="recentgame_quicklinks"><div id="hours">12.5 hours past 2 weeks</div></div></div>
        <div class="recent_game"><div class="recent_game_content"><div class="game_info"><div class="game_info_cap"><img width="184" height="69" alt=""></div>
        <div class="game_info_details">1 234 hrs on record<br>last played on 20 Dec</div><div class="game_name"><a href="#">A game with a rather long name indeed</a></div></div></div></div></div>
        <div class="profile_badges">Badges 12</div><div class="profile_item_links">Games 340</div></div>`)],
    inventory: [`${COMMUNITY}/id/someone/inventory/`, stand([...ECONOMY, `${SHEET}/css/skin_1/economy_inventory.css`],
        `<div class="responsive_page_template_content"><div class="view_inventory_page">
        <div class="inventory_links"><a class="btn_medium btn_green_white_innerfade" href="#"><span>Trade offers</span></a><a class="btn_medium btn_grey_white_innerfade" href="#" data-must><span>More...</span></a></div>
        <div class="filter_ctn"><div class="filter_label">Search</div><div class="filter_control_ctn"><input type="text" class="filter_search_box" data-must placeholder="Begin typing to search your items"></div>
        <div class="filter_tag_button">Show advanced filters</div></div>
        <div class="item_desc_content"><h1 data-must>An item with quite a long name of its very own</h1><div class="item_market_actions">
        <div data-must>Starting at: 710,53 USD. Volume: 1 234 sold in the last 24 hours</div>
        <a class="item_market_action_button item_market_action_button_green" href="#" data-must><span class="item_market_action_button_edge item_market_action_button_left"></span>
        <span class="item_market_action_button_contents">Sell</span><span class="item_market_action_button_edge item_market_action_button_right"></span></a></div></div></div></div>`)],
    tradeoffer: [`${COMMUNITY}/tradeoffer/new/`, stand([...ECONOMY, `${SHEET}/css/skin_1/trade.css`],
        `<div class="pagecontent"><div class="trade_area">
        <div class="trade_left"><div class="trade_box" id="inventory_box"><div class="trade_box_contents"><div id="inventories">
        <div class="inventory_ctn"><div class="inventory_page">${items(8)}</div></div></div></div></div></div>
        <div class="trade_right"><div class="trade_box trade_offer" id="trade_yours"><div class="trade_box_contents"><h2 data-must>Your items</h2><div class="trade_item_box">${items(5)}</div></div></div>
        <div class="trade_box trade_offer" id="trade_theirs"><div class="trade_box_contents"><h2 data-must>Their items</h2><div class="trade_item_box">${items(5)}</div></div></div>
        <div class="trade_confirm_box"><div class="trade_confirmbtn active" data-must><div class="cap left"></div><span>Make Offer to somebody with a long name</span><div class="cap right"></div></div></div></div></div></div>`)],
    sellitem: [`${COMMUNITY}/market/listings/753/Sold`, stand(MARKET, modal('market_sell_dialog',
        `<div class="market_dialog_content" style="min-width:600px"><div data-must>An item with quite a long name of its very own</div>
        <div class="market_dialog_row"><div class="market_dialog_left_column">You receive</div><div class="market_dialog_right_column"><input type="text" id="market_sell_currency_input" value="710,53 USD" data-must></div></div>
        <div class="market_dialog_row"><div class="market_dialog_left_column">Buyer pays</div><div class="market_dialog_right_column"><input type="text" id="market_sell_buyercurrency_input" value="817,10 USD" data-must></div></div>
        <div class="market_dialog_totals_cost" data-must>Steam transaction fee: 35,52 USD</div><div style="clear:both;height:600px">The terms of the market</div>
        <div id="market_sell_dialog_confirm_buttons"><a class="btn_green_white_innerfade btn_medium" href="#" data-must><span>OK, put it up for sale</span></a></div></div>`))],
    buyorder: [`${COMMUNITY}/market/listings/753/Bought`, stand(MARKET, modal('market_buyorder_dialog',
        `<div id="market_buy_commodity_popup"><div class="market_buy_commodity_popup_left_block"><div class="market_buy_commodity_input_row">
        <div class="market_buy_commodity_input_label">Price</div><div class="market_buy_commodity_input"><input type="text" id="market_buy_commodity_input_price" value="710,53" data-must></div></div></div>
        <div class="market_buy_commodity_popup_right_block"><div data-must>Lowest sell order: 710,53 USD, every fee of Steam and of the game in it</div></div>
        <div id="market_buy_commodity_order_total" data-must>1 421,06 USD</div>
        <a class="btn_green_white_innerfade btn_medium" id="market_buyorder_dialog_purchase" href="#" data-must><span>Place order</span></a></div>`))],
    comment: [`${COMMUNITY}/id/someone/status/1`, stand([`${SHEET}/shared/css/shared_global.css`, `${SHEET}/css/globalv2.css`],
        `<div class="commentthread_area"><div class="commentthread_entry"><form>
        <div class="commentthread_user_avatar playerAvatar"><img width="32" height="32" alt=""></div>
        <div class="commentthread_entry_quotebox"><textarea class="commentthread_textarea" rows="1" placeholder="Add a comment"></textarea></div>
        <div class="commentthread_entry_submitlink" style="display:none"><button type="button" class="emoticon_button"></button>
        <button type="submit" class="btn_green_white_innerfade btn_small"><span>Post Comment</span></button></div></form></div>
        <div class="commentthread_comment_container"></div></div><p>The next post</p>`)],
    grouplist: [`${COMMUNITY}/id/someone/groups/`, stand(FRIENDS_SHEETS,
        `<div class="responsive_page_template_content"><div class="pagecontent no_header friends">
        <div class="friends_header_bg" style="height:120px">Someone</div><div class="friends_container">
        <div class="friends_nav"><h4>Groups</h4><a class="icon_item icon_all_groups active"><span class="title">All Groups</span></a>
        <a class="icon_item icon_find_group"><span class="title">Find a Group</span></a></div>
        <div class="friends_content"><div id="groups_list" class="groups_list_ctn pagecontent no_header">
        <div class="profile_groups title_bar"><span class="profile_groups title">All Groups</span>
        <input type="text" id="search_text_box" class="groups_search_text_box" placeholder="Search groups by name"></div>
        <div class="manage_friends_panel">Selected: 0 <a href="#">Leave</a></div>
        <div class="profile_groups search_results" id="search_results">${group('A group with a rather long name of its own')}
        <div id="primaryGroupBreak"></div>${group('Valve')}</div></div></div></div></div></div>`)],
    history: [`${STORE}/account/history/`, stand([`${SHOP_SHEET}/shared/css/shared_global.css`, `${SHOP_SHEET}/css/v6/account.css`],
        `<div class="page_content"><table class="wallet_history_table"><thead><tr><th>Date</th><th>Items</th><th>Type</th><th>Total</th></tr></thead>
        <tbody><tr class="wallet_table_row"><td class="wht_date">20 Dec, 2026</td><td class="wht_items">A game with a rather long name indeed</td>
        <td class="wht_type">Purchase<div>Wallet</div></td><td class="wht_total" data-must><div class="wht_base_price_discounted">
        <div class="wht_discount_pct">-25%</div><div>710 USD<br>532 USD</div></div></td></tr></tbody></table></div>`)],
    account: [`${STORE}/account/`, stand([`${SHOP_SHEET}/shared/css/shared_global.css`],
        `<div class="page_content"><h2 class="pageheader">Account</h2><div style="overflow:hidden">${['', 'preferences', 'familymanagement',
            'languagepreferences', 'cookiepreferences', 'notificationsettings'].map((to) =>
            `<div style="float:left"><a href="${STORE}/account/${to}" style="padding:12px;display:block">Section ${to || 'about'}</a></div>`).join('')}</div></div>`)],
    activity: [`${COMMUNITY}/id/someone/home/`, stand([`${SHEET}/shared/css/shared_global.css`, `${SHEET}/css/globalv2.css`],
        `<form style="padding:8px"><div style="border:1px solid #000;padding:8px;background:#111"><textarea placeholder="Post a status"></textarea></div>
        <div style="text-align:right"><span class="emoticon_button" style="display:inline-block;width:24px;height:24px"></span></div>
        <div style="text-align:right"><button type="submit" class="btn_grey_white_innerfade btn_medium"><span>Post status</span></button></div>
        <div style="margin-left:80px"><a class="btn_blue_white_innerfade btn_medium" href="#" style="display:inline-block;background:linear-gradient(#69c,#468)"><span>Link to a game</span></a></div></form>
        <a id="quiet" class="btn_medium" href="#" style="display:inline-block;height:32px;background:#222;color:#111">Dark words</a>`)],
    payment: [`${STORE}/checkout/`, stand([`${SHOP_SHEET}/shared/css/shared_global.css`],
        `<div class="responsive_page_template_content"><div id="void" style="padding-top:120px;min-height:200px"></div>
        <div style="padding:8px"><p id="wash" style="color:#111;background:linear-gradient(#1b2838,#000);padding:10px">Dark words on a gradient</p>
        <p id="pictured" style="color:#111;padding:10px;background-image:url('data:image/svg+xml,%3Csvg xmlns=%22http://www.w3.org/2000/svg%22 width=%228%22 height=%228%22%3E%3Crect width=%228%22 height=%228%22 fill=%22%23102030%22/%3E%3C/svg%3E')">Dark words on a picture</p>
        <div style="width:900px"><div id="total" style="white-space:nowrap">The total of this purchase, with every tax and fee that goes with it: 710 USD</div>
        <div style="display:flex"><div style="flex:none;width:700px">A rather wide summary of what is bought</div><button type="button" id="buy">Purchase</button></div></div></div>
        <div id="clipped" style="width:900px;overflow:hidden"><div style="width:880px;text-align:right"><span id="far">710 USD</span></div></div>
        <div id="bar" style="background:#000;height:34px;text-align:right"><div class="StoreSalePriceWidgetContainer"><div class="StoreSaleDiscountBox">-35%</div></div></div>
        <div id="tail" style="padding-bottom:300px"></div></div>`)],
    recommended: [`${STORE}/recommended/`, stand([`${SHOP_SHEET}/shared/css/shared_global.css`, `${SHOP_SHEET}/css/v6/recommended.css`],
        `<div class="recommendation_highlight"><div class="header_image"><img width="460" height="215" alt=""></div>
        <div class="highlight_description"><h4>Like what you play</h4><p>Some words about why this one is here.</p></div></div>
        <div class="recommendation_area"><div class="recommendation_row"><div class="author_block">
        <div class="recommendation_author playerAvatar"><img width="40" height="40" alt=""></div><a class="author_name" href="#">A friend with a long name</a></div>
        <div class="recommendation_content"><span class="recommendation_attribution">Recommended</span> <a href="#">Read the review</a></div></div></div>`)],
    // A game of the queue, with Steam's button out of sight and bound as its script binds it.
    queue: [`${STORE}/app/10/`, stand([`${SHOP_SHEET}/shared/css/shared_global.css`],
        `<div class="responsive_page_template_content"><div style="padding:8px"><h2>A game of the queue</h2><p>Some words about this game, enough to read.</p></div>
        <div class="queue_ctn in_queue"><div class="queue_actions_ctn"><div class="next_in_queue_area" style="display:none">
        <div class="btn_next_in_queue btn_next_in_queue_trigger"><div class="next_in_queue_content"><span>Next</span></div></div></div></div></div>
        <form id="next_in_queue_form" action="${STORE}/app/11/"></form></div>
        <script>document.querySelector('.btn_next_in_queue_trigger').addEventListener('click', () => document.getElementById('next_in_queue_form').submit());</script>`)],
    // The newer queue, over a page of the store.
    queueover: [`${STORE}/sale/queue/`, stand([`${SHOP_SHEET}/shared/css/shared_global.css`],
        `<div style="padding:8px">The store</div><div role="dialog" style="position:fixed;inset:0;background:#182030;padding:12px">
        <a href="${STORE}/explore?dq=widget">About the queue</a><p>A game of the queue</p></div>
        <script>addEventListener('keydown', (e) => { if (e.key === 'ArrowRight') document.body.dataset.moved = '1'; });</script>`)],
    // Steam's web chat, of the names its own scripts give the parts. Like them, it draws the site's
    // header only where the page has not said otherwise, and adds a friend's menu after the rest.
    webchat: [`${COMMUNITY}/chat/room`, stand([`${SHEET}/shared/css/shared_global.css`],
        `<div id="top"><a href="${STORE}/">Store</a> <a href="${COMMUNITY}/">Community</a></div>
        <div class="friendsui-container"><div class="chat_main fullheight singlewindow"><div class="chat_main_flex" style="display:flex">
        <div class="friendsListContainer">
        <div class="friendListHeaderContainer friendlistChild titleBarContainer" style="height:60px"><div class="disconnectBlocker"></div></div>
        <div class="quickAccessFriends emptyQuickAccess" style="height:120px"><div class="quickAccessFriendsMessage">Drag friends here</div>
        <div class="quickAccessFriendsMessageDismiss">Got it</div><div class="dropTargetBox"></div></div>
        <div class="friendlistListContainer"><div class="friendlist"><div class="friend online">Friend one</div></div></div></div>
        <div style="flex:1;min-width:0"><div class="chatDialogs"><div class="multiChatDialog"><div class="chatWindow">
        <div class="chatBody">A conversation</div><div class="dropTargetBox" style="border:2px dashed #888;height:80px"></div>
        <div class="chatEntry"><form class="chatEntryChild"><div><textarea></textarea></div><button type="submit">&gt;</button></form>
        <div class="compactableHeight"><div><button type="button">:)</button><button type="button">+</button></div>
        <div class="ChatMessageEntryVoice Inactive"><div class="buttonsContainer"><button type="button">V</button></div></div></div>
        <div class="disconnectBlocker compactableHeight"></div></div></div></div></div></div></div></div></div>
        <script>
        if (!window.__bHideHeader) document.body.insertAdjacentHTML('afterbegin', '<div class="bNnaPQIb9qo-"><a href="${STORE}/">Store</a></div>');
        document.body.insertAdjacentHTML('beforeend', '<div style="position:absolute;left:260px;top:200px;width:230px"><div>' +
            '<div class="friendsContextMenu"><div class="contextMenuItem">Send a message</div><div class="contextMenuItem">Open profile</div></div></div></div>');
        </script>`)],
};

// Words, pictures and controls that stick out past the right edge, outside anything that is
// scrolled sideways on purpose.
function wide() {
    const edge = document.documentElement.clientWidth + 1;
    const found = [];
    const held = (element) => {
        for (let up = element; up && up !== document.body && up !== document.documentElement; up = up.parentElement) {
            const style = getComputedStyle(up);
            const box = up.getBoundingClientRect();
            if (style.overflowX === 'visible' || box.right > edge) continue;
            if (/auto|scroll/.test(style.overflowX) || style.textOverflow === 'ellipsis' || up.scrollWidth > up.clientWidth * 1.5) return true;
            if (box.left > 4 || box.right < edge - 6) return true;
        }
        return false;
    };
    const take = (box, element) => {
        if (box.width < 2 || box.height < 2 || box.right <= edge + 2 || box.left >= edge - 1) return;
        if (!element.checkVisibility({ opacityProperty: true, visibilityProperty: true }) || held(element)) return;
        if (found.length < 12) found.push(`${element.tagName.toLowerCase()}.${String(element.className).split(' ')[0]} ${Math.round(box.right)}`);
    };
    const walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
    const range = document.createRange();
    for (let node = walker.nextNode(); node; node = walker.nextNode()) {
        if (!node.nodeValue.trim()) continue;
        range.selectNodeContents(node);
        take(range.getBoundingClientRect(), node.parentElement);
    }
    for (const element of document.querySelectorAll('img, video, iframe, input, button, select, textarea')) {
        take(element.getBoundingClientRect(), element);
    }
    return { screen: edge - 1, found };
}

// How much room at the top and at the bottom of the page shows nothing at all.
function room() {
    let top = Infinity, bottom = 0;
    const take = (box, element) => {
        if (box.width < 2 || box.height < 2 || box.right <= 0 || box.left >= innerWidth || box.bottom + scrollY <= 0) return;
        if (!element.checkVisibility({ opacityProperty: true, visibilityProperty: true })) return;
        top = Math.min(top, box.top + scrollY);
        bottom = Math.max(bottom, box.bottom + scrollY);
    };
    const walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
    const range = document.createRange();
    for (let node = walker.nextNode(); node; node = walker.nextNode()) {
        if (!node.nodeValue.trim()) continue;
        range.selectNodeContents(node);
        take(range.getBoundingClientRect(), node.parentElement);
    }
    for (const element of document.body.querySelectorAll('*')) {
        const box = element.getBoundingClientRect();
        if (element.matches('img, video, canvas, iframe, svg, input, button, select, textarea')
            || box.height < innerHeight && getComputedStyle(element).backgroundImage.includes('url(')) take(box, element);
    }
    // A long list of the newer pages keeps the place of what it has not drawn with empty blocks, each
    // higher than the screen: not room that is seen, as long as scrolling there fills them, which is
    // checked apart.
    const slots = [...document.querySelectorAll('[style*="min-height"]')].filter((e) => !e.childElementCount && !e.textContent.trim()
        && parseFloat(e.style.minHeight) >= innerHeight);
    const height = document.documentElement.scrollHeight - slots.reduce((sum, e) => sum + e.getBoundingClientRect().height, 0);
    if (slots.length) slots[0].setAttribute('data-look-slot', '');
    // A page shorter than the screen has room under it by nature.
    return { top: Math.round(top), tail: height > innerHeight + 4 ? Math.round(height - bottom) : 0 };
}

// What a rule of the skin's squeezed, cut or laid one thing over another.
function crushed() {
    const found = [];
    const seen = (e) => e.checkVisibility({ opacityProperty: true, visibilityProperty: true });
    const say = (what, e) => { if (found.length < 12) found.push(`${what} ${(e.textContent.trim() || String(e.className)).slice(0, 30)}`); };
    // Held to less than half the screen, a block with words in it is a column of letters.
    for (const element of document.querySelectorAll('[style*="max-width"]')) {
        if (element.style.getPropertyPriority('max-width') === 'important' && parseFloat(element.style.maxWidth) < innerWidth / 2
            && element.textContent.trim().length > 20 && seen(element)) say('squeezed', element);
    }
    for (const price of document.querySelectorAll('.discount_pct, .discount_original_price, .discount_final_price')) {
        const box = price.getBoundingClientRect();
        if (!box.width || box.left < 0 || box.right > innerWidth || !seen(price)) continue;
        if (price.matches('.discount_pct') && price.scrollWidth > price.clientWidth + 1) say('price cut', price);
        for (let up = price.parentElement, depth = 0; up && depth < 3; up = up.parentElement, depth++) {
            const held = up.getBoundingClientRect();
            if (/hidden|clip/.test(getComputedStyle(up).overflowX) && (box.left < held.left - 2 || box.right > held.right + 2)) { say('price cut', price); break; }
        }
    }
    // Neither percent of a discount may lose its top or bottom to a block of one line's height.
    for (const percent of document.querySelectorAll('.discount_pct, .bundle_base_discount')) {
        if (!seen(percent)) continue;
        const range = document.createRange();
        range.selectNodeContents(percent);
        const words = range.getBoundingClientRect();
        for (let up = percent, depth = 0; words.height && up && depth < 3; up = up.parentElement, depth++) {
            const held = up.getBoundingClientRect();
            if (held.height >= 12 && /hidden|clip/.test(getComputedStyle(up).overflowY) && (words.top < held.top - 2 || words.bottom > held.bottom + 2)) { say('percent cut in height', percent); break; }
        }
    }
    for (const row of document.querySelectorAll('.forum_topic')) {
        const bottom = row.getBoundingClientRect().bottom;
        if ([...row.querySelectorAll('.forum_topic_name, .forum_topic_op')].some((e) => seen(e) && e.getBoundingClientRect().bottom > bottom + 2)) say('out of its row', row);
    }
    for (const choice of document.querySelectorAll('.favoritesRadioText')) {
        if (seen(choice) && choice.getBoundingClientRect().right > document.documentElement.clientWidth + 1) say('off the screen', choice);
    }
    for (const row of document.querySelectorAll('.forum_topic')) {
        const name = row.querySelector('.forum_topic_name'), author = row.querySelector('.forum_topic_op');
        if (name && author && seen(author) && author.getBoundingClientRect().left < name.getBoundingClientRect().left - 4) say('author out of line', author);
    }
    // What makes the root a box that scrolls stops Steam's long lists from drawing further down.
    if (/auto|scroll|hidden/.test(getComputedStyle(document.documentElement).overflowY)) found.push('the root scrolls by itself');
    for (const row of document.querySelectorAll('.badge_title_row')) {
        const title = row.querySelector('.badge_title');
        if (title && seen(title) && title.getBoundingClientRect().bottom > row.getBoundingClientRect().bottom + 2) say('out of its bar', title);
    }
    // A bundle's old percent has room of its own at the top of the pill, over the new one. In a block
    // of one line Steam puts it beside the new one, where the two must only not run into each other.
    const lines = (e) => { const range = document.createRange(); range.selectNodeContents(e); return range.getBoundingClientRect(); };
    for (const block of document.querySelectorAll('.discount_block:not(.no_discount)')) {
        const old = block.querySelector('.bundle_base_discount'), now = block.querySelector('.discount_pct');
        if (!old || !now || !seen(old) || !seen(now)) continue;
        const a = lines(old), b = lines(now);
        const crammed = block.matches('body:not(.v7) .discount_block:not(.discount_block_inline)')
            ? a.top < now.getBoundingClientRect().top + 3 || a.bottom > b.top + 3
            : a.left < b.right - 1 && a.right > b.left + 1 && a.top < b.bottom - 1 && a.bottom > b.top + 1;
        if (crammed) say('discounts crammed', block);
    }
    const badges = document.querySelector('.profile_badges_header_title');
    if (badges && seen(badges) && badges.getBoundingClientRect().height > 48) say('broken heading', badges);
    // The strip with a sale price of the newer pages is not painted as a button would be.
    for (const price of document.querySelectorAll('[class*="StoreSalePriceWidgetContainer"]')) {
        for (let up = price.parentElement; up && up.getBoundingClientRect().height < 64; up = up.parentElement) {
            const style = getComputedStyle(up);
            if (parseFloat(style.borderTopLeftRadius) >= 8 && !/rgba\(.*, 0\)$|transparent/.test(style.backgroundColor)) { say('empty button beside', price); break; }
        }
    }
    return found;
}

// Words on the screen that are dark on dark. What is behind them is read off a picture of the page
// taken without its words, so gradients and pictures count as they look. [darkroom] is an empty
// page in which the picture is looked at.
async function faint(page, darkroom) {
    const seen = await page.evaluate(() => {
        const words = [];
        const walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
        const range = document.createRange();
        for (let node = walker.nextNode(); node && words.length < 400; node = walker.nextNode()) {
            const element = node.parentElement;
            const text = node.nodeValue.trim();
            // Words with a dark edge read on anything; what cannot be pressed is meant to be faint.
            if (!text || element.closest('.dv-halo, :disabled, .disabled, .btn_disabled, [aria-disabled="true"]')) continue;
            if (!element.checkVisibility({ opacityProperty: true, visibilityProperty: true })) continue;
            range.selectNodeContents(node);
            const box = range.getClientRects()[0];
            if (!box || box.width < 4 || box.height < 6 || box.left < 0 || box.top < 0 || box.right > visualViewport.width || box.bottom > visualViewport.height) continue;
            const hit = document.elementFromPoint(box.left + box.width / 2, box.top + box.height / 2);
            if (!hit || !(element.contains(hit) || hit.contains(element))) continue;
            words.push({ x: box.left, y: box.top, w: box.width, h: box.height, color: getComputedStyle(element).color, what: text.slice(0, 30) });
        }
        const bare = document.createElement('style');
        bare.id = 'look-bare';
        const all = 'html:not(#a#b#c) *';
        bare.textContent = `${all}, ${all}::before, ${all}::after, ${all}::placeholder` + ' { color: transparent !important; -webkit-text-fill-color: transparent !important; text-shadow: none !important; transition: none !important }';
        document.body.appendChild(bare);
        return { words, width: visualViewport.width };
    });
    const picture = await page.screenshot({ scale: 'css' });
    await page.evaluate(() => document.getElementById('look-bare').remove());
    return darkroom.evaluate(async ({ png, words, width }) => {
        const image = new Image();
        image.src = `data:image/png;base64,${png}`;
        await image.decode();
        const canvas = document.createElement('canvas');
        canvas.width = image.width;
        canvas.height = image.height;
        const paint = canvas.getContext('2d', { willReadFrequently: true });
        paint.drawImage(image, 0, 0);
        const scale = image.width / width;
        const light = (c) => [0.2126, 0.7152, 0.0722].reduce((sum, part, i) => {
            const v = c[i] / 255;
            return sum + part * (v <= 0.03928 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4);
        }, 0);
        const found = [];
        for (const word of words) {
            const color = (word.color.match(/[\d.]+/g) || []).map(Number);
            const alpha = color.length > 3 ? color[3] : 1;
            if (!word.color.startsWith('rgb') || alpha < 0.1) continue;
            const behind = [];
            for (let i = 1; i <= 5; i++) {
                for (let j = 1; j <= 3; j++) {
                    behind.push(paint.getImageData(Math.floor((word.x + word.w * i / 6) * scale), Math.floor((word.y + word.h * j / 4) * scale), 1, 1).data);
                }
            }
            const ground = behind.sort((a, b) => light(a) - light(b))[7];
            const a = light([0, 1, 2].map((i) => color[i] * alpha + ground[i] * (1 - alpha))), b = light(ground);
            const contrast = (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05);
            if (contrast < 2.2 && a < 0.2 && b < 0.2 && found.length < 12) found.push(`${word.what} ${contrast.toFixed(1)}`);
        }
        return found;
    }, { png: picture.toString('base64'), words: seen.words, width: seen.width });
}

(async () => {
    fs.mkdirSync(results, { recursive: true });
    const browser = await chromium.launch();
    let failed = false;
    const darkroom = await browser.newPage();
    // What every dressed page is held to, public or stand-in. [most] is the room allowed at its ends.
    const sound = async (page, label, most) => {
        const report = (what, ok, found) => {
            if (ok) return;
            console.log('FAIL', label, what, JSON.stringify(found));
            failed = true;
        };
        await page.evaluate(() => window.scrollTo(0, 0));
        await page.waitForTimeout(500);
        const sticking = await page.evaluate(wide);
        report('sticks out of the screen', !sticking.found.length, sticking);
        const ends = await page.evaluate(room);
        report('empty room at an end of the page', ends.top <= most.top && ends.tail <= most.tail, ends);
        const squeezed = await page.evaluate(crushed);
        report('squeezed, cut or overlapping', !squeezed.length, squeezed);
        if (await page.$('[data-look-slot]')) {
            await page.evaluate(() => document.querySelector('[data-look-slot]').scrollIntoView());
            await page.waitForTimeout(4000);
            report('a kept place of the list stays empty', await page.evaluate(() => {
                const slot = document.querySelector('[data-look-slot]');
                return !slot || slot.childElementCount > 0 || parseFloat(slot.style.minHeight) < innerHeight;
            }), {});
            await page.evaluate(() => window.scrollTo(0, 0));
            await page.waitForTimeout(500);
        }
        const unread = await faint(page, darkroom);
        report('dark words on a dark ground', !unread.length, unread);
    };
    const phone = { ...devices['Pixel 7'], locale: 'ru-RU' };
    for (const dressed of [false, true]) {
        const context = await browser.newContext(phone);
        await context.addCookies([STORE, COMMUNITY].map((url) => ({ name: 'Steam_Language', value: 'russian', url })));
        if (dressed) await context.addInitScript(script);
        for (const [name, address] of Object.entries(PAGES)) {
            const page = await context.newPage();
            const label = `${name}-${dressed ? 'after' : 'before'}`;
            try {
                await page.goto(address, { waitUntil: 'domcontentloaded', timeout: 60000 });
                await page.waitForTimeout(3000);
                await page.evaluate(`${fit}(${phone.viewport.width}, ${dressed ? 0 : 480})`);
                await page.waitForTimeout(7000);
                await page.screenshot({ path: `${results}/${label}.png` });
                for (let i = 2; i <= 4; i++) {
                    await page.mouse.wheel(0, 750);
                    await page.waitForTimeout(700);
                    await page.screenshot({ path: `${results}/${label}-${i}.png` });
                }
                // In either look nothing may be cut off at the edge of the screen.
                const sticking = await page.evaluate(wide);
                console.log(label, JSON.stringify(sticking));
                if (sticking.found.length) {
                    console.log(label, 'FAIL sticks out of the screen');
                    failed = true;
                }
                if (dressed) {
                    // The room of the menu row that is not shown must not stay as a gap above the cart.
                    await sound(page, label, { top: name === 'cart' ? 60 : 120, tail: 240 });
                    // A rule that hides too much leaves a page with nothing to read.
                    const read = await page.evaluate(() => document.body.innerText.trim().length);
                    if (read < 80) {
                        console.log(name, 'FAIL the dressed page is blank');
                        failed = true;
                    }
                    // Room kept alike at both sides. Steam's pages replace what arrays can do: plain loops only.
                    const kept = await page.evaluate((page) => {
                        const screen = document.documentElement.clientWidth;
                        const boxes = (s) => {
                            const got = [];
                            for (const e of document.querySelectorAll(s)) if (e.getClientRects().length) got[got.length] = e.getBoundingClientRect();
                            return got;
                        };
                        if (page === 'home') {
                            for (const card of document.querySelectorAll('.apphub_Card')) {
                                const picture = card.querySelector('.apphub_CardContentPreviewImage');
                                if (!picture || !picture.getClientRects().length) continue;
                                const out = card.getBoundingClientRect(), in_ = picture.getBoundingClientRect();
                                if (in_.left - out.left < 10 || out.right - in_.right < 10) return 'a picture touches its card';
                            }
                        }
                        if (page === 'profile') {
                            for (const s of ['.responsive_status_info .profile_in_game', '.profile_count_link_preview_ctn', '.profile_item_links .profile_count_link']) {
                                const box = boxes(s)[0];
                                if (box && Math.abs(box.left - 8) > 1) return `${s} stands ${box.left} from the side`;
                            }
                            const more = document.querySelector('.profile_summary_footer .whiteLink');
                            if (more && more.getClientRects().length && getComputedStyle(more).color !== 'rgb(61, 220, 132)') return '"read more" looks like plain words';
                        }
                        if (page === 'inventory') {
                            const items = boxes('#active_inventory_page .itemHolder');
                            let left = screen, right = 0;
                            for (let i = 0; i < items.length; i++) {
                                left = Math.min(left, items[i].left);
                                right = Math.max(right, items[i].right);
                            }
                            if (items.length > 5 && Math.abs(left - (screen - right)) > 3) return `items stand ${left} and ${screen - right} from the sides`;
                        }
                        return '';
                    }, name);
                    if (kept) {
                        console.log(label, 'FAIL', kept);
                        failed = true;
                    }
                    fs.writeFileSync(`${results}/${name}.html`, await page.content());
                }
            } catch (error) {
                console.log('could not open', label, error.message.split('\n')[0]);
            }
            await page.close();
        }
        await context.close();
    }

    // The chat's two views.
    const context = await browser.newContext(phone);
    await context.addInitScript(script);
    await context.route(`${COMMUNITY}/chat/`, (route) => route.fulfill({ contentType: 'text/html', body: CHAT }));
    const page = await context.newPage();
    await page.goto(`${COMMUNITY}/chat/`);
    const check = (what, ok) => { console.log(ok ? 'PASS' : 'FAIL', what); failed = failed || !ok; };
    await page.screenshot({ path: `${results}/chat-friends.png` });
    const ends = { top: 60, tail: 60 };
    await sound(page, 'chat-friends', ends);
    check('the friends take the screen', await page.isVisible('.friendsListContainer') && !(await page.isVisible('.chat_area')));
    await page.click('text=Friend one');
    await page.screenshot({ path: `${results}/chat-talking.png` });
    await sound(page, 'chat-talking', ends);
    check('a friend opens the conversation', await page.isVisible('.chat_area') && !(await page.isVisible('.friendsListContainer')));
    // The app's own "back" asks the page, which has no button of its own for it.
    const back = () => page.evaluate(() => window.__dvBack());
    check('the way back shows the friends', await back() && await page.isVisible('.friendsListContainer') && !(await page.isVisible('.chat_area')));
    check('from the friends the way back is the app\'s', !(await back()));
    // The pages of a signed-in player, in the stand-ins.
    for (const [name, [address, body]] of Object.entries(STANDS)) {
        const own = await browser.newContext(MONEY.includes(name) ? { ...phone, viewport: { width: 360, height: 740 } } : phone);
        await own.addInitScript(script);
        await own.route(address, (route) => route.fulfill({ contentType: 'text/html', body }));
        const shown = await own.newPage();
        await shown.goto(address);
        // The chat shows its conversation, not the friends.
        if (name === 'webchat') await shown.evaluate(() => document.documentElement.classList.add('dv-talking'));
        await shown.waitForTimeout(3000);
        await shown.screenshot({ path: `${results}/stand-${name}.png` });
        await sound(shown, `stand-${name}`, ends);
        const got = await shown.evaluate(() => {
            const box = (s) => document.querySelector(s).getBoundingClientRect();
            const all = (s) => [...document.querySelectorAll(s)].map((e) => e.getBoundingClientRect());
            const screen = document.documentElement.clientWidth;
            return {
                screen,
                price: document.querySelector('.wht_total') && box('.wht_total').right,
                rows: all('.dv-menu a').map((r) => [Math.round(r.left), Math.round(r.width)].join()),
                quiet: document.querySelector('#quiet') && getComputedStyle(document.querySelector('#quiet')).color,
                picture: document.querySelector('.header_image') && box('.header_image').right,
            };
        });
        if (name === 'history') {
            check('a purchase is a card', await shown.evaluate(() => {
                const style = getComputedStyle(document.querySelector('.wallet_table_row'));
                return style.display === 'grid' && parseFloat(style.borderTopLeftRadius) >= 16;
            }));
        }
        if (name === 'preferences') {
            const got2 = await shown.evaluate(() => {
                const box = (s) => document.querySelector(s).getBoundingClientRect();
                const round = (s) => getComputedStyle(document.querySelector(s)).borderTopLeftRadius;
                return { first: box('.account_setting_sub_block_1-2'), second: box('.account_setting_sub_block_2-3'), screen: document.documentElement.clientWidth,
                    link: [box('.account_manage_link').height, parseFloat(round('.account_manage_link'))],
                    mark: [box('.help_tooltip').width, box('.help_tooltip').height, round('.help_tooltip')], label: box('label').height };
            });
            check('each setting is a row across the screen', got2.second.top >= got2.first.bottom - 1 && got2.first.width >= got2.screen - 60 && got2.second.width >= got2.screen - 60);
            check('what manages a setting is a pill', got2.link[0] >= 34 && got2.link[1] >= 16);
            check('a question mark is round', got2.mark[0] === got2.mark[1] && got2.mark[2] === '50%');
            check('a box to tick has a row to be hit in', got2.label >= 40);
        }
        if (name === 'profile') {
            const own2 = await shown.evaluate(() => {
                const box = (s) => document.querySelector(s).getBoundingClientRect();
                const style = (s) => getComputedStyle(document.querySelector(s));
                const texts = ['.profile_in_game_header', '.profile_in_game_name', '.profile_recentgame_header h2', '#hours', '.game_name', '.game_info_details'].map(box);
                return {
                    buttons: ['#btn_add_friend', '#bare'].map((s) => [style(s).backgroundColor, style(s).backgroundImage, parseFloat(style(s).borderTopLeftRadius)]),
                    screen: document.documentElement.clientWidth,
                    out: texts.filter((r) => r.left < 0 || r.right > document.documentElement.clientWidth).length,
                    over: texts.filter((r, i) => texts.some((o, j) => j > i && r.left < o.right - 1 && r.right > o.left + 1 && r.top < o.bottom - 1 && r.bottom > o.top + 1)).length,
                    tile: parseFloat(style('.recent_game').borderTopLeftRadius),
                    gap: box('.profile_item_links').top - box('.profile_badges').bottom,
                };
            });
            check('"Add friend" is the app\'s button, by either name', own2.buttons.every(([color, image, round]) => color === 'rgb(61, 220, 132)' && image === 'none' && round >= 16));
            check('status, activity and hours are whole and apart', own2.out === 0 && own2.over === 0);
            check('the profile\'s tiles are round and close', own2.tile >= 16 && own2.gap <= 16);
        }
        if (name === 'history') check('the price of a purchase is on the screen', got.price <= got.screen);
        if (name === 'account') check('the sections of the account are rows', got.rows.length === 6 && new Set(got.rows).size === 1);
        if (name === 'activity') {
            const post = await shown.evaluate(() => {
                const row = ['.emoticon_button', 'form button[type="submit"]', 'form a.btn_medium'].map((s) => {
                    const box = document.querySelector(s).getBoundingClientRect();
                    return { left: box.left, right: box.right, middle: box.top + box.height / 2, top: box.top, height: box.height };
                }).sort((a, b) => a.left - b.left);
                return { row, field: document.querySelector('textarea').getBoundingClientRect().bottom, screen: document.documentElement.clientWidth };
            });
            check('the smiley, the game to link and "Post" are one even row under the field', post.row.every((r, i) =>
                r.top >= post.field && r.right <= post.screen && Math.abs(r.middle - post.row[0].middle) <= 2 && Math.abs(r.height - 40) <= 2
                && (i === 0 || r.left >= post.row[i - 1].right)));
            check('no word of the post row is cut, however long', await shown.evaluate(() => {
                document.querySelector('form a.btn_medium span').textContent = 'Attach one of the games from the library to this status';
                return [...document.querySelectorAll('.dv-control')].every((e) => e.scrollWidth <= e.clientWidth + 1 && e.scrollHeight <= e.clientHeight + 1);
            }));
            check('bare words are in the middle of their button', await shown.evaluate(() => {
                const button = document.querySelector('#quiet');
                const range = document.createRange();
                range.selectNodeContents(button);
                const box = button.getBoundingClientRect(), words = range.getBoundingClientRect();
                return Math.abs(box.top + box.bottom - words.top - words.bottom) <= 4 && Math.abs(box.left + box.right - words.left - words.right) <= 4
                    && words.left - box.left >= 12;
            }));
            check('dark words on a dark button are made light', got.quiet === 'rgb(244, 247, 251)');
        }
        if (name === 'comment') {
            const comment = await shown.evaluate(() => {
                const area = document.querySelector('.commentthread_area');
                const field = document.querySelector('textarea');
                const painted = (e) => {
                    const style = getComputedStyle(e);
                    return parseFloat(style.borderTopWidth) > 0 || !/rgba\(.*, 0\)$|transparent/.test(style.backgroundColor) || style.boxShadow !== 'none';
                };
                let frames = 0;
                for (let up = field.parentElement; up !== area.parentElement; up = up.parentElement) frames += painted(up);
                const got = { frames, round: parseFloat(getComputedStyle(field).borderTopLeftRadius),
                    block: area.getBoundingClientRect().height, field: field.getBoundingClientRect().height };
                // As Steam does once the field is written in.
                document.querySelector('.commentthread_entry_submitlink').style.display = '';
                const under = ['.emoticon_button', 'button[type="submit"]'].map((s) => document.querySelector(s).getBoundingClientRect());
                got.row = Math.abs(under[0].top + under[0].height / 2 - under[1].top - under[1].height / 2);
                got.under = Math.min(under[0].top, under[1].top) - field.getBoundingClientRect().bottom;
                return got;
            });
            check('a comment\'s field is one pill', comment.frames === 0 && comment.round >= 16);
            check('the block of a comment is as tall as its field', comment.block <= comment.field + 10);
            check('a comment\'s buttons come in one row under the field', comment.row <= 3 && comment.under >= 0);
        }
        if (name === 'grouplist') {
            const groups = await shown.evaluate(() => {
                const boxes = (s) => [...document.querySelectorAll(s)].map((e) => e.getBoundingClientRect());
                const search = boxes('#search_text_box')[0];
                const rows = boxes('.group_block');
                return {
                    screen: document.documentElement.clientWidth,
                    own: boxes('.friends_header_bg, .manage_friends_panel').reduce((sum, b) => sum + b.height, 0),
                    search: [search.width, search.height],
                    rows: rows.map((r) => [r.left, r.right, r.top, r.bottom]),
                    actions: boxes('.actions a').map((r) => [r.left, r.right, r.height]),
                };
            });
            check('the groups have no second header and no idle panel', groups.own === 0);
            check('the search for groups is a field across the screen', groups.search[0] >= groups.screen - 40 && groups.search[1] >= 40);
            check('the groups are a list', groups.rows.length === 2 && groups.rows[1][2] >= groups.rows[0][3]
                && groups.rows.every((r) => r[0] >= 0 && r[1] <= groups.screen));
            check('what may be done with a group is a button', groups.actions.length === 4
                && groups.actions.every((a) => a[0] >= 0 && a[1] <= groups.screen && a[2] >= 40));
        }
        if (MONEY.includes(name)) {
            // Each thing to be agreed to can be brought on the screen, whole, with nothing over it.
            const unseen = await shown.evaluate(() => [...document.querySelectorAll('[data-must]')].filter((element) => {
                element.scrollIntoView({ block: 'nearest', inline: 'nearest' });
                const lines = [...element.getClientRects()];
                return !(lines.length && lines.every((box) => box.width > 0 && box.height > 0 && box.left >= 0 && box.top >= 0
                    && box.right <= document.documentElement.clientWidth && box.bottom <= innerHeight
                    && element.contains(document.elementFromPoint(box.left + box.width / 2, box.top + box.height / 2)))
                    && (element.tagName === 'INPUT' || element.scrollWidth <= element.clientWidth + 1));
            }).map((element) => (element.textContent.trim() || element.className).slice(0, 30)));
            console.log(name, 'not seen whole', JSON.stringify(unseen));
            check(`all that is agreed to in ${name} is seen whole at 360`, !unseen.length);
        }
        // What agrees to something, or leads to it, is high enough to hit, with its words off the ends.
        if (name === 'inventory' || name === 'buyorder' || name === 'sellitem') {
            check(`the buttons of ${name} are roomy`, await shown.evaluate(() => {
                const buttons = [...document.querySelectorAll('.inventory_links a, #market_buyorder_dialog_purchase, #market_sell_dialog_confirm_buttons a')];
                return buttons.length > 0 && buttons.every((button) => {
                    const range = document.createRange();
                    range.selectNodeContents(button.querySelector('span'));
                    const box = button.getBoundingClientRect(), words = range.getBoundingClientRect();
                    return box.height >= 40 && words.left - box.left >= 12 && box.right - words.right >= 12;
                });
            }));
        }
        if (name === 'inventory') {
            check('the search in the inventory is a field across the screen', await shown.evaluate(() =>
                document.querySelector('.filter_search_box').getBoundingClientRect().width >= document.documentElement.clientWidth - 40));
        }
        if (name === 'recommended') {
            const row = await shown.evaluate(() => {
                const face = document.querySelector('.recommendation_author').getBoundingClientRect();
                return {
                    over: [...document.querySelectorAll('.recommendation_row a')].filter((a) => {
                        const box = a.getBoundingClientRect();
                        return box.left < face.right && box.right > face.left && box.top < face.bottom && box.bottom > face.top;
                    }).length,
                    size: parseFloat(getComputedStyle(document.querySelector('.recommendation_attribution')).fontSize),
                };
            });
            check('a face lies over no link', row.over === 0);
            check('the small words of a recommendation can be read', row.size >= 13);
        }
        if (name === 'queue') {
            await own.route(/\/app\/11\//, (route) => route.fulfill({ contentType: 'text/html', body: 'The next game' }));
            const gone = () => shown.waitForURL(/\/app\/11\//, { timeout: 5000 }).then(() => true, () => false);
            // A window of Steam's over the game: "Next" is put away, and a swipe leads nowhere.
            await shown.evaluate(() => {
                document.body.insertAdjacentHTML('beforeend', '<div class="newmodal" style="position:fixed;inset:40px">Buy this game?</div>');
            });
            await shown.waitForTimeout(1000);
            check('"Next" is not over a window of Steam\'s', !(await shown.isVisible('#dv-next')));
            await shown.evaluate(() => document.querySelector('.newmodal').remove());
            await shown.waitForTimeout(1000);
            await shown.click('#dv-next', { timeout: 5000 }).catch(() => {});
            check('"Next" goes on to the next game of the queue', await gone());
            await shown.goto(address);
            await shown.waitForTimeout(1000);
            await shown.evaluate(() => {
                const target = document.querySelector('h2');
                const at = (x) => new Touch({ identifier: 1, target, clientX: x, clientY: 300 });
                target.dispatchEvent(new TouchEvent('touchstart', { bubbles: true, touches: [at(300)], changedTouches: [at(300)] }));
                target.dispatchEvent(new TouchEvent('touchend', { bubbles: true, touches: [], changedTouches: [at(60)] }));
            });
            check('a swipe to the left goes on to the next game of the queue', await gone());
        }
        if (name === 'queueover') {
            check('the queue over the store ends above "Next"', await shown.evaluate(() =>
                document.querySelector('[role="dialog"]').getBoundingClientRect().bottom <= document.querySelector('#dv-next').getBoundingClientRect().top));
            await shown.click('#dv-next', { timeout: 5000 }).catch(() => {});
            check('"Next" moves the queue that lies over the store', await shown.evaluate(() => document.body.dataset.moved === '1'));
            await shown.evaluate(() => {
                document.body.insertAdjacentHTML('beforeend', '<div role="dialog" style="position:fixed;inset:40px">Add to the cart?</div>');
            });
            await shown.waitForTimeout(1000);
            check('"Next" is not over a window above the queue', !(await shown.isVisible('#dv-next')));
        }
        if (name === 'payment') {
            const paid = await shown.evaluate(() => {
                const one = (s) => document.querySelector(s);
                one('#buy').scrollIntoView({ inline: 'nearest' });
                return {
                    voids: ['#void', '#tail'].map((s) => [one(s).offsetHeight, getComputedStyle(one(s)).display]),
                    wash: getComputedStyle(one('#wash')).color,
                    edge: getComputedStyle(one('#pictured')).textShadow,
                    buy: one('#buy').getBoundingClientRect().right,
                    screen: document.documentElement.clientWidth,
                    cut: (() => {
                        for (let up = one('#far').parentElement; up !== document.body; up = up.parentElement) {
                            if (up.scrollWidth > up.clientWidth + 1 && /hidden|clip/.test(getComputedStyle(up).overflowX)) return true;
                        }
                        return false;
                    })(),
                };
            });
            check('the total at the end of a long line is on the screen', await shown.evaluate(() => {
                const range = document.createRange();
                range.selectNodeContents(document.querySelector('#total'));
                return [...range.getClientRects()].every((box) => box.left >= 0 && box.right <= document.documentElement.clientWidth + 1);
            }));
            check('a price in a block that cut it off can be swiped to', !paid.cut);
            check('the strip with a sale price is not painted as a button', await shown.evaluate(() =>
                /rgba\(.*, 0\)$|transparent/.test(getComputedStyle(document.querySelector('#bar')).backgroundColor)));
            check('empty room goes where money is paid, its blocks stay', paid.voids.every(([height, display]) => height <= 8 && display !== 'none'));
            check('dark words on a dark gradient are made light', paid.wash === 'rgb(244, 247, 251)');
            check('dark words on a picture get an edge to be read by', paid.edge !== 'none');
            check('the button beside a wide block is in reach', paid.buy > 0 && paid.buy <= paid.screen + 1);
        }
        if (name === 'recommended') check('the recommended game\'s picture fits', got.picture <= got.screen);
        if (name === 'webchat') {
            const chat = await shown.evaluate(() => {
                const height = (s) => [...document.querySelectorAll(s)].reduce((sum, e) => sum + e.getBoundingClientRect().height, 0);
                const menu = document.querySelector('.friendsContextMenu').getBoundingClientRect();
                const entry = [...document.querySelectorAll('.chatEntry textarea, .chatEntry button')].map((e) => {
                    const box = e.getBoundingClientRect();
                    return { left: box.left, right: box.right, bottom: box.bottom, width: box.width, height: box.height,
                        button: e.tagName === 'BUTTON', round: getComputedStyle(e).borderTopLeftRadius };
                });
                const got = {
                    screen: document.documentElement.clientWidth,
                    header: height('#top') + height('.bNnaPQIb9qo-'),
                    menu: [menu.left, menu.right],
                    look: getComputedStyle(document.querySelector('.friendsContextMenu').parentElement).backgroundColor,
                    entry,
                    talking: height('.dropTargetBox'),
                };
                // The friends' view, where the hint and the empty title bar would stand.
                document.documentElement.classList.remove('dv-talking');
                got.friends = height('.quickAccessFriends, .dropTargetBox, .friendListHeaderContainer');
                got.first = document.querySelector('.friend').getBoundingClientRect().top;
                return got;
            });
            check('the website\'s header is not over the chat', chat.header === 0);
            check('a friend\'s menu is within the screen', chat.menu[0] >= 0 && chat.menu[1] <= chat.screen);
            check('a friend\'s menu has the app\'s look', chat.look === 'rgb(37, 48, 70)');
            check('the field and its buttons are one even row', chat.entry.length === 5 && chat.entry.every((r, i) =>
                r.right <= chat.screen && Math.abs(r.bottom - chat.entry[0].bottom) <= 2 && (i === 0 || r.left >= chat.entry[i - 1].right)));
            check('the buttons of the entry are round', chat.entry.every((r) => !r.button || r.width === 40 && r.height === 40 && r.round === '50%'));
            check('no hint, drag frame or empty bar is left', chat.talking === 0 && chat.friends === 0 && chat.first <= 40);
        }
        await own.close();
    }

    await browser.close();
    process.exit(failed ? 1 : 0);
})();
