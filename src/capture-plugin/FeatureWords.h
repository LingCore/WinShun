#pragma once

// The words that bring up one of the screenshot's functions in the search box
// without the plugin's keyword typed first ("录屏", "贴图", "ocr"): nobody who
// has not read the manual types "cap". Only a word typed whole, so that
// 截图汇总 is still a search for files.
//
// plugin.json's regex trigger is pattern(), word for word: Win顺 asks the
// plugin only then. tst_capturesettings holds the two together.

#include <QString>
#include <QStringList>
#include <QStringView>

#include <array>

namespace ws::featurewords {

struct Feature {
    QStringView item;  // the id of its row in the plugin's list
    QStringView words; // "|" between them: Chinese, pinyin, English
};

inline constexpr std::array kFeatures {
    Feature {u"start", u"截图|截屏|屏幕截图|jietu|jieping|screenshot"},
    Feature {u"record", u"录屏|屏幕录制|录制屏幕|luping|screen recording|screen record|record screen"},
    Feature {u"long", u"长截图|滚动截图|截长图|changjietu|gundongjietu|long screenshot|scrolling screenshot"},
    Feature {u"last", u"贴图|tietu|pin image|pin picture"},
    Feature {u"ocr", u"识别文字|识别屏幕文字|read text on screen|文字识别|提取文字|图片转文字|识字|ocr|shibiewenzi|wenzishibie"},
    Feature {u"ocrTable", u"识别表格|识别屏幕表格|read screen table|read table on screen|表格识别|提取表格"},
    Feature {u"translate", u"截图翻译|屏幕翻译|jietufanyi|screen translate"},
    Feature {u"delay", u"延时截图|延迟截图|定时截图|yanshijietu"},
    Feature {u"captureWindow", u"窗口截图|截窗口"},
    Feature {u"captureScreen", u"全屏截图|截全屏"},
    Feature {u"present", u"白板|激光笔|屏幕画笔|baiban|whiteboard"},
};

// The row the words typed ask for; empty when they ask for none.
inline QString itemFor(QStringView typed)
{
    const QStringView asked = typed.trimmed();
    for (const Feature& feature : kFeatures) {
        for (const QStringView word : feature.words.split(u'|')) {
            if (asked.compare(word, Qt::CaseInsensitive) == 0)
                return feature.item.toString();
        }
    }
    return {};
}

inline QString pattern()
{
    QStringList words;
    for (const Feature& feature : kFeatures)
        words.append(feature.words.toString());
    return QStringLiteral("(?i)^(?:") + words.join(u'|') + QStringLiteral(")$");
}

} // namespace ws::featurewords
