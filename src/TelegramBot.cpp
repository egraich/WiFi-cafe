#include "TelegramBot.h"

#ifndef WIFI_CAFE_DEBUG
#define FB_NO_FILE
#endif
#include <FastBot2.h>
#include <WiFi.h>
#ifdef WIFI_CAFE_DEBUG
#include <esp_wifi.h>
#endif
#include <string.h>

#include "OrderManager.h"
#ifdef WIFI_CAFE_DEBUG
#include "WiFiBeacon.h"
#endif
#include "config.h"

namespace {

constexpr size_t kMaxSsidBytes = OrderManager::MAX_NAME_BYTES;
constexpr size_t kMaxOrderNameBytes = 26;
constexpr size_t kMaxActiveEntries = OrderManager::MAX_ORDERS;
constexpr size_t kManagePageSize = 10;
constexpr int kProgressStep = 20;
constexpr uint16_t kLongPollMs = 60000;
constexpr uint16_t kHttpTimeoutMs = 5000;

enum class InputState : uint8_t {
    Idle,
    WaitingOrderName,
    WaitingAnnouncement
};

FastBot2 bot;
InputState inputState = InputState::Idle;
int32_t promptMessageID = 0;
Order botSnapshot[OrderManager::MAX_ORDERS];

void deleteCommandsForScope(const char* scopeType) {
    fb::Packet p = bot.beginPacket(tg_cmd::deleteMyCommands);
    p[tg_api::scope]('{');
    p[tg_api::type] = scopeType;
    p('}');
    bot.sendPacket(p, true);
}

void clearLegacyCommandScopes() {
    deleteCommandsForScope("all_private_chats");
    deleteCommandsForScope("all_group_chats");
}

void sendLocalizedCommands(const char* langCode, const char* const cmds[][2], size_t count) {
    fb::Packet p = bot.beginPacket(tg_cmd::setMyCommands);
    p[tg_api::commands]('[');
    for (size_t i = 0; i < count; ++i) {
        p('{');
        p[tg_api::command] = cmds[i][0];
        p[tg_api::description].escape(cmds[i][1]);
        p('}');
    }
    p(']');
    if (langCode != nullptr && langCode[0] != '\0') {
        p[tg_api::language_code] = langCode;
    }
    bot.sendPacket(p, true);
}

void registerBotCommands() {
    static const char* const kCommandsRu[][2] = {
        {"start",  "Открыть меню управления"},
        {"new",    "Создать заказ (/new Имя)"},
        {"ad",     "Создать объявление (/ad Текст)"},
        {"manage", "Управление сохранёнными сетями"},
        {"list",   "Список активных трансляций"},
        {"clear",  "Очистить все заказы и объявления"},
        {"help",   "Справка и описание команд"}
    };
    static const char* const kCommandsBe[][2] = {
        {"start",  "Адкрыць меню кіравання"},
        {"new",    "Стварыць заказ (/new Імя)"},
        {"ad",     "Стварыць аб'яву (/ad Тэкст)"},
        {"manage", "Кіраванне захаванымі сеткамі"},
        {"list",   "Спіс актыўных трансляцый"},
        {"clear",  "Ачысціць усе заказы і аб'явы"},
        {"help",   "Даведка і апісанне каманд"}
    };
    static const char* const kCommandsEn[][2] = {
        {"start",  "Open control menu"},
        {"new",    "Create order (/new Name)"},
        {"ad",     "Broadcast Wi-Fi text (/ad Text)"},
        {"manage", "Manage saved broadcasts"},
        {"list",   "Show active Wi-Fi broadcasts"},
        {"clear",  "Remove all active entries"},
        {"help",   "Help and command guide"}
    };
    constexpr size_t kRuCount = sizeof(kCommandsRu) / sizeof(kCommandsRu[0]);
    constexpr size_t kBeCount = sizeof(kCommandsBe) / sizeof(kCommandsBe[0]);
    constexpr size_t kEnCount = sizeof(kCommandsEn) / sizeof(kCommandsEn[0]);

    clearLegacyCommandScopes();
    sendLocalizedCommands("", kCommandsRu, kRuCount);
    sendLocalizedCommands("ru", kCommandsRu, kRuCount);
    sendLocalizedCommands("be", kCommandsBe, kBeCount);
    sendLocalizedCommands("en", kCommandsEn, kEnCount);
}

void sendLocalizedDescription(const char* langCode, const char* description) {
    fb::Packet p = bot.beginPacket(tg_cmd::setMyDescription);
    p[tg_api::description].escape(description);
    if (langCode != nullptr && langCode[0] != '\0') {
        p[tg_api::language_code] = langCode;
    }
    bot.sendPacket(p, true);
}

void sendLocalizedShortDescription(const char* langCode, const char* shortDesc) {
    fb::Packet p = bot.beginPacket(tg_cmd::setMyShortDescription);
    p[tg_api::short_description].escape(shortDesc);
    if (langCode != nullptr && langCode[0] != '\0') {
        p[tg_api::language_code] = langCode;
    }
    bot.sendPacket(p, true);
}

void registerBotDescriptions() {
    static constexpr const char* kDescRu =
        "Система управления очередью «Wi-Fi Cafe»: транслирует статус заказов и объявления "
        "прямо в список Wi-Fi сетей смартфонов через динамические SSID на ESP32.\n"
        "Репозиторий: https://github.com/egraich/WiFi-cafe";
    static constexpr const char* kDescBe =
        "Сістэма кіравання чаргой «Wi-Fi Cafe»: транслюе статус заказаў і аб'явы "
        "непасрэдна ў спіс Wi-Fi сетак смартфонаў праз дынамічныя SSID на ESP32.\n"
        "Рэпазіторый: https://github.com/egraich/WiFi-cafe";
    static constexpr const char* kDescEn =
        "Queue management system \"Wi-Fi Cafe\": broadcasts order progress and announcements "
        "directly to guests' smartphones via dynamic Wi-Fi SSIDs on ESP32.\n"
        "Repo: https://github.com/egraich/WiFi-cafe";

    static constexpr const char* kShortRu = "Бот управления Wi-Fi Cafe от @egraich";
    static constexpr const char* kShortBe = "Бот кіравання Wi-Fi Cafe ад @egraich";
    static constexpr const char* kShortEn = "Bot for managing @egraich's Wi-Fi Cafe";

    sendLocalizedDescription("", kDescRu);
    sendLocalizedDescription("ru", kDescRu);
    sendLocalizedDescription("be", kDescBe);
    sendLocalizedDescription("en", kDescEn);

    sendLocalizedShortDescription("", kShortRu);
    sendLocalizedShortDescription("ru", kShortRu);
    sendLocalizedShortDescription("be", kShortBe);
    sendLocalizedShortDescription("en", kShortEn);
}

String escapeHtml(const char* raw) {
    String out;
    size_t len = strlen(raw);
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        char c = raw[i];
        switch (c) {
            case '&': out += F("&amp;"); break;
            case '<': out += F("&lt;"); break;
            case '>': out += F("&gt;"); break;
            default: out += c; break;
        }
    }
    return out;
}

void buildMainMenuKeyboard(fb::InlineKeyboard& ikb) {
    ikb.addButton("➕ Новый заказ", "btn_new_order", fb::KeyStyle::Success).newRow();
    ikb.addButton("📢 Создать объявление", "btn_new_announce", fb::KeyStyle::Primary);
}

void buildOrderKeyboard(fb::InlineKeyboard& ikb) {
    ikb.addButton("⬅️", "btn_prev", fb::KeyStyle::Primary)
       .addButton("➡️", "btn_next", fb::KeyStyle::Primary)
       .newRow();
    ikb.addButton("🗑 DELETE", "btn_del", fb::KeyStyle::Danger);
}

void buildAnnouncementKeyboard(fb::InlineKeyboard& ikb) {
    ikb.addButton("🗑 DELETE", "btn_del", fb::KeyStyle::Danger);
}

void buildCancelKeyboard(fb::InlineKeyboard& ikb) {
    ikb.addButton("❌ Отмена", "cancel_input", fb::KeyStyle::Danger);
}

String buildHostText(int id, const char* name, uint8_t progress) {
    return "Order <code>#" + String(id) + "</code>\n" +
           "Name: <code>" + escapeHtml(name) + "</code>\n" +
           "Progress: <code>" + String(progress) + "%</code>";
}

String buildAnnouncementText(int id, const char* text) {
    return "📢 Announcement <code>#" + String(id) + "</code>\n" +
           "SSID: <code>" + escapeHtml(text) + "</code> (<code>" +
           String(strlen(text)) + "/" + String(kMaxSsidBytes) + " B</code>)";
}

void sendMainMenu(const fb::ID& chatID, const String& header) {
    fb::Message msg(header, chatID);
    msg.mode = fb::Message::Mode::HTML;

    fb::InlineKeyboard ikb;
    buildMainMenuKeyboard(ikb);
    msg.setKeyboard(&ikb);

    bot.sendMessage(msg, false);
}

void deleteTrackedPrompt(const fb::ID& chatID) {
    if (promptMessageID != 0) {
        bot.deleteMessage(chatID, static_cast<uint32_t>(promptMessageID), false);
        promptMessageID = 0;
    }
}

void startInputPrompt(InputState state, const fb::ID& chatID, const String& text) {
    deleteTrackedPrompt(chatID);
    inputState = state;

    fb::Message promptMsg(text, chatID);
    promptMsg.mode = fb::Message::Mode::HTML;

    fb::InlineKeyboard cancelKb;
    buildCancelKeyboard(cancelKb);
    promptMsg.setKeyboard(&cancelKb);

    bot.sendMessage(promptMsg, true);
    promptMessageID = static_cast<int32_t>(bot.lastBotMessage());
}

void showPromptError(InputState retryState, const fb::ID& chatID, const String& errText) {
    inputState = retryState;

    fb::InlineKeyboard cancelKb;
    buildCancelKeyboard(cancelKb);

    if (promptMessageID != 0) {
        fb::TextEdit et;
        et.text = errText;
        et.chatID = chatID;
        et.messageID = static_cast<uint32_t>(promptMessageID);
        et.mode = fb::Message::Mode::HTML;
        et.setKeyboard(&cancelKb);
        bot.editText(et, false);
        return;
    }

    fb::Message promptMsg(errText, chatID);
    promptMsg.mode = fb::Message::Mode::HTML;
    promptMsg.setKeyboard(&cancelKb);
    bot.sendMessage(promptMsg, true);
    promptMessageID = static_cast<int32_t>(bot.lastBotMessage());
}

bool validateSsidInput(const String& text, size_t maxBytes, const fb::ID& chatID, InputState retryState) {
    if (orderManager.getCount() >= kMaxActiveEntries) {
        String err = "⚠️ Достигнут лимит активных записей (<code>" + String(kMaxActiveEntries) +
                     "</code>).\nУдали старый заказ или используй <code>/clear</code>.";
        showPromptError(retryState, chatID, err);
        return false;
    }

    size_t byteLen = text.length();
    if (byteLen > maxBytes) {
        size_t excess = byteLen - maxBytes;
        String err = "⚠️ Текст не помещается в SSID!\n"
                     "Сейчас: <code>" + String(byteLen) + "/" + String(maxBytes) +
                     "</code> байт (лишних: <code>" + String(excess) + "</code>).\n"
                     "Кириллица = 2 байта, эмодзи = 4 байта.\n"
                     "Введи текст короче:";
        showPromptError(retryState, chatID, err);
        return false;
    }

    return true;
}

void createOrderCard(const String& name, const fb::ID& chatID) {
    Order newOrder;
    if (!orderManager.addOrder(name.c_str(), 0, false, newOrder)) {
        showPromptError(
            InputState::Idle,
            chatID,
            "⚠️ Не удалось создать заказ: достигнут лимит записей."
        );
        return;
    }

    fb::Message msg(buildHostText(newOrder.id, newOrder.name, newOrder.progress), chatID);
    msg.mode = fb::Message::Mode::HTML;

    fb::InlineKeyboard ikb;
    buildOrderKeyboard(ikb);
    msg.setKeyboard(&ikb);

    bot.sendMessage(msg, true);
    orderManager.setOrderMessageID(newOrder.id, static_cast<int32_t>(bot.lastBotMessage()));
}

void createAnnouncementCard(const String& text, const fb::ID& chatID) {
    Order newItem;
    if (!orderManager.addOrder(text.c_str(), 0, true, newItem)) {
        showPromptError(
            InputState::Idle,
            chatID,
            "⚠️ Не удалось создать объявление: достигнут лимит записей."
        );
        return;
    }

    fb::Message msg(buildAnnouncementText(newItem.id, newItem.name), chatID);
    msg.mode = fb::Message::Mode::HTML;

    fb::InlineKeyboard ikb;
    buildAnnouncementKeyboard(ikb);
    msg.setKeyboard(&ikb);

    bot.sendMessage(msg, true);
    orderManager.setOrderMessageID(newItem.id, static_cast<int32_t>(bot.lastBotMessage()));
}

void buildManagePanel(size_t page, String& outText, fb::InlineKeyboard& outKb) {
    size_t count = orderManager.copySnapshot(botSnapshot, OrderManager::MAX_ORDERS);
    size_t totalPages = (count == 0) ? 1 : ((count + kManagePageSize - 1) / kManagePageSize);
    if (page >= totalPages) page = totalPages - 1;

    outText = "<b>🗂 Управление памятью (NVS Flash)</b>\n"
              "Активно: <code>" + String(count) + "/" + String(OrderManager::MAX_ORDERS) + "</code> | "
              "Канал: <code>" + String(WiFi.channel()) + "</code> | "
              "Heap: <code>" + String(ESP.getFreeHeap() / 1024) + " KB</code>";

    if (count == 0) {
        outText += "\n\nПамять пуста — активных сетей нет.";
        outKb.addButton("✖️ Закрыть", "mclose");
        return;
    }

    size_t startIdx = page * kManagePageSize;
    size_t endIdx = startIdx + kManagePageSize;
    if (endIdx > count) endIdx = count;

    outText += "\nНажми на сеть, чтобы удалить её из эфира и памяти";
    if (totalPages > 1) {
        outText += " (стр. <code>" + String(page + 1) + "/" + String(totalPages) + "</code>)";
    }
    outText += ":";

    for (size_t i = startIdx; i < endIdx; ++i) {
        const Order& item = botSnapshot[i];
        String label = item.isAnnouncement
            ? ("🗑 📢 #" + String(item.id) + " " + String(item.name))
            : ("🗑 ☕ #" + String(item.id) + " " + String(item.name) + ": " + String(item.progress) + "%");
        String cbData = "mdel_" + String(item.id) + "_" + String(page);
        outKb.addButton(label, cbData).newRow();
    }

    if (totalPages > 1) {
        size_t prevPage = (page > 0) ? (page - 1) : (totalPages - 1);
        size_t nextPage = (page + 1 < totalPages) ? (page + 1) : 0;
        outKb.addButton("⬅️", "mpage_" + String(prevPage), fb::KeyStyle::Primary)
             .addButton(String(page + 1) + "/" + String(totalPages), "mnoop")
             .addButton("➡️", "mpage_" + String(nextPage), fb::KeyStyle::Primary)
             .newRow();
    }

    outKb.addButton("🧹 Очистить всё", "mclear_all", fb::KeyStyle::Danger)
         .addButton("✖️ Закрыть", "mclose");
}

void sendManagePanel(const fb::ID& chatID, size_t page = 0) {
    String text;
    fb::InlineKeyboard ikb;
    buildManagePanel(page, text, ikb);

    fb::Message msg(text, chatID);
    msg.mode = fb::Message::Mode::HTML;
    msg.setKeyboard(&ikb);
    bot.sendMessage(msg, false);
}

void refreshManagePanel(const fb::ID& chatID, uint32_t messageID, size_t page = 0) {
    String text;
    fb::InlineKeyboard ikb;
    buildManagePanel(page, text, ikb);

    fb::TextEdit et;
    et.text = text;
    et.chatID = chatID;
    et.messageID = messageID;
    et.mode = fb::Message::Mode::HTML;
    et.setKeyboard(&ikb);
    bot.editText(et, false);
}

void addRichTableCell(fb::Packet& p, const char* text, bool isHeader, const char* align) {
    p('{');
    p[F("is_header")] = isHeader;
    p[F("align")] = align;
    p[F("valign")] = F("middle");
    p[F("text")]('{');
    p[F("type")] = F("text");
    p[F("text")].escape(text);
    p('}');
    p('}');
}

bool sendRichBroadcastTable(const fb::ID& chatID, const Order* items, size_t count) {
    String header = "Активные трансляции (" + String(count) + "/" +
                    String(OrderManager::MAX_ORDERS) + ") | Канал: " +
                    String(WiFi.channel()) + " | Heap: " +
                    String(ESP.getFreeHeap() / 1024) + " KB";

    fb::Packet p = bot.beginPacket(F("sendRichMessage"));
    p[tg_api::chat_id] = chatID;
    p[F("rich_message")]('{');
    p[F("blocks")]('[');

    p('{');
    p[F("type")] = F("paragraph");
    p[F("text")]('{');
    p[F("type")] = F("text");
    p[F("text")].escape(header.c_str());
    p('}');
    p('}');

    p('{');
    p[F("type")] = F("table");
    p[F("is_bordered")] = true;
    p[F("is_striped")] = true;
    p[F("is_compact")] = true;
    p[F("cells")]('[');

    p('[');
    addRichTableCell(p, "#", true, "left");
    addRichTableCell(p, "Wi-Fi SSID", true, "left");
    addRichTableCell(p, "Байт", true, "right");
    p(']');

    for (size_t i = 0; i < count; ++i) {
        const Order& item = items[i];
        String idCol = (item.isAnnouncement ? "📢 #" : "☕ #") + String(item.id);
        String ssidCol = item.isAnnouncement
            ? String(item.name)
            : (String(item.name) + ": " + String(item.progress) + "%");
        String bytesCol = String(ssidCol.length()) + "/" + String(kMaxSsidBytes);

        p('[');
        addRichTableCell(p, idCol.c_str(), false, "left");
        addRichTableCell(p, ssidCol.c_str(), false, "left");
        addRichTableCell(p, bytesCol.c_str(), false, "right");
        p(']');
    }

    p(']');
    p('}');
    p(']');
    p('}');

    fb::Result res = bot.sendPacket(p, true);
    if (res.type() == fb::Result::Type::OK) {
        return true;
    }

#ifdef WIFI_CAFE_DEBUG
    Serial.print("[RichMsg] fallback: ");
    Serial.println(res.getError());
#endif
    return false;
}

void sendBroadcastList(const fb::ID& chatID) {
    size_t count = orderManager.copySnapshot(botSnapshot, OrderManager::MAX_ORDERS);

    if (count > 0 && sendRichBroadcastTable(chatID, botSnapshot, count)) {
        return;
    }

    String out = "<b>Активные трансляции</b> (<code>" +
                 String(count) + "/" + String(OrderManager::MAX_ORDERS) + "</code>)\n" +
                 "Канал: <code>" + String(WiFi.channel()) + "</code> | " +
                 "Heap: <code>" + String(ESP.getFreeHeap() / 1024) + " KB</code>\n\n";

    if (count == 0) {
        out += "Эфир пуст.";
    } else {
        for (size_t i = 0; i < count; ++i) {
            const Order& item = botSnapshot[i];
            if (item.isAnnouncement) {
                out += "📢 <code>#" + String(item.id) + "</code> — <code>" +
                       escapeHtml(item.name) + "</code> (<code>" +
                       String(strlen(item.name)) + "/" + String(kMaxSsidBytes) + " B</code>)\n";
            } else {
                String ssid = String(item.name) + ": " + String(item.progress) + "%";
                out += "☕ <code>#" + String(item.id) + "</code> — <code>" +
                       escapeHtml(ssid.c_str()) + "</code> (<code>" +
                       String(ssid.length()) + "/" + String(kMaxSsidBytes) + " B</code>)\n";
            }
        }
    }

    fb::Message msg(out, chatID);
    msg.mode = fb::Message::Mode::HTML;
    bot.sendMessage(msg, false);
}

void sendHelpMessage(const fb::ID& chatID, Text langCode) {
    String text;
    if (langCode.startsWith("be")) {
        text =
            "<b>Даведка Wi-Fi Cafe</b>\n\n"
            "<code>/start</code> — адкрыць меню кіравання\n"
            "<code>/new</code> або <code>/new Імя</code> — стварыць заказ (да 26 байт)\n"
            "<code>/ad</code> або <code>/ad Тэкст</code> — стварыць аб'яву без працэнтаў (да 32 байт)\n"
            "<code>/manage</code> — кіраванне захаванымі сеткамі (па 10 на старонку)\n"
            "<code>/list</code> — табліца актыўных трансляцый\n"
            "<code>/clear</code> — ачысціць усе заказы і аб'явы\n"
            "<code>/help</code> — гэтая даведка\n\n"
            "<b>Ліміт SSID:</b> 32 байты UTF-8 (кірыліца = 2 байты, эмодзі = 4 байты).\n"
            "<b>Памяць:</b> усе запісы захоўваюцца ў NVS Flash і аднаўляюцца пасля перазагрузкі (да 40 адначасова).";
    } else if (langCode.startsWith("en")) {
        text =
            "<b>Wi-Fi Cafe Help</b>\n\n"
            "<code>/start</code> — open control menu\n"
            "<code>/new</code> or <code>/new Name</code> — create order (up to 26 bytes)\n"
            "<code>/ad</code> or <code>/ad Text</code> — broadcast text without % (up to 32 bytes)\n"
            "<code>/manage</code> — manage saved networks (10 per page)\n"
            "<code>/list</code> — table of active broadcasts\n"
            "<code>/clear</code> — remove all orders and announcements\n"
            "<code>/help</code> — this help guide\n\n"
            "<b>SSID limit:</b> 32 UTF-8 bytes (Cyrillic = 2 bytes, emoji = 4 bytes).\n"
            "<b>Persistence:</b> entries are saved to NVS Flash and restored on reboot (up to 40 active).";
    } else {
        text =
            "<b>Справка Wi-Fi Cafe</b>\n\n"
            "<code>/start</code> — открыть меню управления\n"
            "<code>/new</code> или <code>/new Имя</code> — создать заказ (до 26 байт)\n"
            "<code>/ad</code> или <code>/ad Текст</code> — создать объявление без процентов (до 32 байт)\n"
            "<code>/manage</code> — управление сохранёнными сетями (по 10 на страницу)\n"
            "<code>/list</code> — таблица активных трансляций\n"
            "<code>/clear</code> — очистить все заказы и объявления\n"
            "<code>/help</code> — эта справка\n\n"
            "<b>Лимит SSID:</b> 32 байта UTF-8 (кириллица = 2 байта, эмодзи = 4 байта).\n"
            "<b>Память:</b> записи сохраняются в NVS Flash и восстанавливаются после перезагрузки (до 40 одновременно).";
    }

    fb::Message msg(text, chatID);
    msg.mode = fb::Message::Mode::HTML;
    bot.sendMessage(msg, false);
}

void clearAllBroadcasts(const fb::ID& chatID, uint32_t skipMessageID = 0) {
    deleteTrackedPrompt(chatID);
    inputState = InputState::Idle;

    int32_t msgIds[OrderManager::MAX_ORDERS] = {};
    size_t cleared = orderManager.clearAll(msgIds, OrderManager::MAX_ORDERS);

    for (size_t i = 0; i < OrderManager::MAX_ORDERS; ++i) {
        if (msgIds[i] != 0 && static_cast<uint32_t>(msgIds[i]) != skipMessageID) {
            bot.deleteMessage(chatID, static_cast<uint32_t>(msgIds[i]), false);
        }
    }

    if (skipMessageID != 0) {
        return;
    }

    String text = (cleared > 0)
        ? ("🧹 Очищено записей: <code>" + String(cleared) + "</code>")
        : "Эфир уже пуст.";
    fb::Message msg(text, chatID);
    msg.mode = fb::Message::Mode::HTML;
    bot.sendMessage(msg, false);
}

bool extractCommandArg(const String& msgText, const char* cmd, String& outArg) {
    size_t cmdLen = strlen(cmd);
    if (!msgText.startsWith(cmd)) return false;
    if (msgText.length() > cmdLen) {
        char next = msgText[cmdLen];
        if (next != ' ' && next != '\t' && next != '\n' && next != '@') return false;
    }
    if (msgText.length() > cmdLen && msgText[cmdLen] == '@') {
        int spaceIdx = msgText.indexOf(' ', cmdLen);
        outArg = (spaceIdx >= 0) ? msgText.substring(spaceIdx + 1) : "";
    } else {
        outArg = msgText.substring(cmdLen);
    }
    outArg.trim();
    return true;
}

void handleCallbackQuery(fb::Update& u) {
    Text chatIdText = u.query().message().chat().id();
    if (chatIdText != ADMIN_ID) return;

    fb::ID chatID = chatIdText;
    uint32_t messageID = u.query().message().id();
    Text queryID = u.query().id();
    Text queryData = u.query().data();

    if (queryData.startsWith("mpage_")) {
        size_t page = static_cast<size_t>(queryData.substring(6).toInt());
        refreshManagePanel(chatID, messageID, page);
        bot.answerCallbackQuery(queryID, Text(), false, false);
        return;
    }

    if (queryData.startsWith("mdel_")) {
        String payload = queryData.substring(5).toString();
        int sepIdx = payload.indexOf('_');
        int id = (sepIdx >= 0) ? payload.substring(0, sepIdx).toInt() : payload.toInt();
        size_t page = (sepIdx >= 0) ? static_cast<size_t>(payload.substring(sepIdx + 1).toInt()) : 0;

        int32_t cardMsgId = 0;
        bool removed = orderManager.removeOrderById(id, &cardMsgId);
        if (removed && cardMsgId != 0 && static_cast<uint32_t>(cardMsgId) != messageID) {
            bot.deleteMessage(chatID, static_cast<uint32_t>(cardMsgId), false);
        }
        refreshManagePanel(chatID, messageID, page);
        bot.answerCallbackQuery(
            queryID,
            removed ? "Удалено из эфира и памяти" : "Уже удалено",
            false,
            false
        );
        return;
    }

    size_t dataHash = queryData.hash();
    switch (dataHash) {
        case SH("mnoop"):
            bot.answerCallbackQuery(queryID, Text(), false, false);
            return;

        case SH("mclear_all"):
            clearAllBroadcasts(chatID, messageID);
            refreshManagePanel(chatID, messageID, 0);
            bot.answerCallbackQuery(queryID, "Память очищена", false, false);
            return;

        case SH("mclose"):
            bot.answerCallbackQuery(queryID, Text(), false, false);
            bot.deleteMessage(chatID, messageID, false);
            return;

        case SH("btn_new_order"):
            bot.answerCallbackQuery(queryID, Text(), false, false);
            startInputPrompt(
                InputState::WaitingOrderName,
                chatID,
                "Введи имя клиента (до <code>" + String(kMaxOrderNameBytes) +
                "</code> байт; кириллица = 2 байта, эмодзи = 4):"
            );
            return;

        case SH("btn_new_announce"):
            bot.answerCallbackQuery(queryID, Text(), false, false);
            startInputPrompt(
                InputState::WaitingAnnouncement,
                chatID,
                "Введи текст объявления (до <code>" + String(kMaxSsidBytes) +
                "</code> байт, без процентов; кириллица = 2 байта, эмодзи = 4):"
            );
            return;

        case SH("cancel_input"):
            inputState = InputState::Idle;
            promptMessageID = 0;
            bot.answerCallbackQuery(queryID, Text(), false, false);
            bot.deleteMessage(chatID, messageID, false);
            return;

        case SH("btn_del"):
            orderManager.removeOrder(static_cast<int32_t>(messageID));
            bot.answerCallbackQuery(queryID, Text(), false, false);
            bot.deleteMessage(chatID, messageID, false);
            return;

        case SH("btn_next"):
        case SH("btn_prev"): {
            int delta = (dataHash == SH("btn_next")) ? kProgressStep : -kProgressStep;
            Order updatedOrder;
            AdjustResult res = orderManager.adjustProgressByMessageID(
                static_cast<int32_t>(messageID),
                delta,
                updatedOrder
            );
            if (res == AdjustResult::Updated) {
                fb::TextEdit et;
                et.text = buildHostText(updatedOrder.id, updatedOrder.name, updatedOrder.progress);
                et.chatID = chatID;
                et.messageID = messageID;
                et.mode = fb::Message::Mode::HTML;

                fb::InlineKeyboard ikb;
                buildOrderKeyboard(ikb);
                et.setKeyboard(&ikb);

                bot.editText(et, false);
                bot.answerCallbackQuery(queryID, Text(), false, false);
            } else if (res == AdjustResult::NotFound) {
                bot.answerCallbackQuery(queryID, "Заказ не найден", false, false);
            } else {
                bot.answerCallbackQuery(queryID, Text(), false, false);
            }
            return;
        }

        default:
            bot.answerCallbackQuery(queryID, Text(), false, false);
            return;
    }
}

#ifdef WIFI_CAFE_DEBUG
void sendDebugReport(const fb::ID& chatID) {
    BeaconDebugStats st = getBeaconDebugStats();
    int8_t txPower = 0;
    esp_wifi_get_max_tx_power(&txPower);
    wifi_ps_type_t psMode = WIFI_PS_NONE;
    esp_wifi_get_ps(&psMode);

    String out = "<b>🛠 Debug Report</b>\n";
    out += "Build: <code>" __DATE__ " " __TIME__ "</code>\n";
    out += "Wi-Fi: <code>ch=" + String(WiFi.channel()) +
           " rssi=" + String(WiFi.RSSI()) +
           "dBm ip=" + WiFi.localIP().toString() + "</code>\n";
    out += "Radio: <code>txPwr=" + String(txPower) +
           " ps=" + String(static_cast<int>(psMode)) + "</code>\n";
    out += "Slots: <code>" + String(st.activeSlots) + "/" + String(OrderManager::MAX_ORDERS) +
           "</code> | Cycle: <code>" + String(st.lastCycleMs) + "ms</code> | Pace: <code>" +
           String(st.lastPacingMs) + "ms</code>\n";
    out += "TX: <code>ok=" + String(st.txOk) +
           " nomem=" + String(st.txNoMem) +
           " err=" + String(st.txOtherErr) +
           " last=" + String(st.lastErr) + "</code>\n";
    out += "Heap: <code>free=" + String(ESP.getFreeHeap() / 1024) +
           "K min=" + String(ESP.getMinFreeHeap() / 1024) +
           "K maxBlk=" + String(ESP.getMaxAllocHeap() / 1024) + "K</code>\n";
    out += "BeaconStackFree: <code>" + String(st.taskStackFreeBytes) + " B</code>\n";

    if (st.lastFrameLen > 0) {
        out += "LastFrame (<code>" + String(st.lastFrameLen) + " B</code>):\n<code>";
        char hexBuf[4];
        for (uint16_t i = 0; i < st.lastFrameLen; ++i) {
            snprintf(hexBuf, sizeof(hexBuf), "%02X", st.lastFrame[i]);
            out += hexBuf;
            if (i + 1 < st.lastFrameLen) {
                out += ((i + 1) % 16 == 0) ? "\n" : " ";
            }
        }
        out += "</code>";
    } else {
        out += "LastFrame: <code>none</code>";
    }

    fb::Message msg(out, chatID);
    msg.mode = fb::Message::Mode::HTML;
    bot.sendMessage(msg, false);
}
#endif

void handleTextMessage(fb::Update& u) {
    Text chatIdText = u.message().chat().id();
    if (chatIdText != ADMIN_ID) return;

    fb::ID chatID = chatIdText;
    uint32_t messageID = u.message().id();

#ifdef WIFI_CAFE_DEBUG
    if (u.message().hasDocument()) {
        Text docName = u.message().document().name();
        if (docName.endsWith(".bin")) {
            pauseWiFiBeacons();
            bot.sendMessage(
                fb::Message("⏳ OTA: скачиваю и прошиваю " + docName.toString() + "...", chatID),
                true
            );
            bot.updateFlash(u.message().document(), chatIdText);
        }
        return;
    }
#endif

    String msgText = u.message().text().toString();
    msgText.trim();

    String arg;
#ifdef WIFI_CAFE_DEBUG
    if (extractCommandArg(msgText, "/debug", arg)) {
        bot.deleteMessage(chatID, messageID, false);
        sendDebugReport(chatID);
        return;
    }
#endif

    if (extractCommandArg(msgText, "/start", arg)) {
        bot.deleteMessage(chatID, messageID, false);
        sendMainMenu(
            chatID,
            "<b>Wi-Fi Cafe</b>\nКоманды: <code>/new</code>, <code>/ad</code>, <code>/manage</code>, <code>/list</code>, <code>/clear</code>, <code>/help</code>"
        );
        return;
    }

    if (extractCommandArg(msgText, "/help", arg)) {
        bot.deleteMessage(chatID, messageID, false);
        sendHelpMessage(chatID, u.message().from().languageCode());
        return;
    }

    if (extractCommandArg(msgText, "/manage", arg)) {
        bot.deleteMessage(chatID, messageID, false);
        sendManagePanel(chatID);
        return;
    }

    if (extractCommandArg(msgText, "/list", arg)) {
        bot.deleteMessage(chatID, messageID, false);
        sendBroadcastList(chatID);
        return;
    }

    if (extractCommandArg(msgText, "/clear", arg)) {
        bot.deleteMessage(chatID, messageID, false);
        clearAllBroadcasts(chatID);
        return;
    }

    if (extractCommandArg(msgText, "/new", arg)) {
        bot.deleteMessage(chatID, messageID, false);
        if (arg.length() > 0) {
            deleteTrackedPrompt(chatID);
            inputState = InputState::Idle;
            if (validateSsidInput(arg, kMaxOrderNameBytes, chatID, InputState::WaitingOrderName)) {
                createOrderCard(arg, chatID);
            }
        } else {
            startInputPrompt(
                InputState::WaitingOrderName,
                chatID,
                "Введи имя клиента (до <code>" + String(kMaxOrderNameBytes) +
                "</code> байт; кириллица = 2 байта, эмодзи = 4):"
            );
        }
        return;
    }

    if (extractCommandArg(msgText, "/announce", arg) || extractCommandArg(msgText, "/ad", arg)) {
        bot.deleteMessage(chatID, messageID, false);
        if (arg.length() > 0) {
            deleteTrackedPrompt(chatID);
            inputState = InputState::Idle;
            if (validateSsidInput(arg, kMaxSsidBytes, chatID, InputState::WaitingAnnouncement)) {
                createAnnouncementCard(arg, chatID);
            }
        } else {
            startInputPrompt(
                InputState::WaitingAnnouncement,
                chatID,
                "Введи текст объявления (до <code>" + String(kMaxSsidBytes) +
                "</code> байт, без процентов; кириллица = 2 байта, эмодзи = 4):"
            );
        }
        return;
    }

    if (inputState != InputState::Idle && msgText.length() > 0) {
        bot.deleteMessage(chatID, messageID, false);
        if (inputState == InputState::WaitingOrderName) {
            if (!validateSsidInput(msgText, kMaxOrderNameBytes, chatID, InputState::WaitingOrderName)) {
                return;
            }
            inputState = InputState::Idle;
            deleteTrackedPrompt(chatID);
            createOrderCard(msgText, chatID);
        } else if (inputState == InputState::WaitingAnnouncement) {
            if (!validateSsidInput(msgText, kMaxSsidBytes, chatID, InputState::WaitingAnnouncement)) {
                return;
            }
            inputState = InputState::Idle;
            deleteTrackedPrompt(chatID);
            createAnnouncementCard(msgText, chatID);
        }
    }
}

void handleUpdate(fb::Update& u) {
    if (u.isQuery()) {
        handleCallbackQuery(u);
    } else if (u.isMessage()) {
        handleTextMessage(u);
    }
}

}

void setupTelegramBot() {
    bot.setToken(BOT_TOKEN);
    bot.setTimeout(kHttpTimeoutMs);
    bot.onUpdate(handleUpdate);
    bot.setPollMode(fb::Poll::Long, kLongPollMs);
    bot.skipUpdates(-1);
}

void tickTelegramBot() {
    bot.tick();
}

void sendStartupNotification() {
    registerBotCommands();
    registerBotDescriptions();
    String text = "<b>Wi-Fi Cafe запущен!</b>\n"
                  "Команды: <code>/new</code>, <code>/ad</code>, <code>/manage</code>, <code>/list</code>, <code>/clear</code>, <code>/help</code>";
    size_t savedCount = orderManager.getCount();
    if (savedCount > 0) {
        text += "\nВосстановлено из памяти: <code>" + String(savedCount) + "</code> (управлять: <code>/manage</code>)";
    }
    sendMainMenu(ADMIN_ID, text);
}
