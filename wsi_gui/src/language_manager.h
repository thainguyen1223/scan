#pragma once

#include <QString>
#include <functional>
#include <vector>

// Singleton quản lý ngôn ngữ hiển thị (VI / EN).
// Dùng macro LM_TR(vi, en) để lấy chuỗi theo ngôn ngữ hiện tại.
// Đăng ký callback retranslateUi() bằng addCallback() từ mỗi widget.
class LanguageManager {
public:
    enum class Lang { VI, EN };

    static LanguageManager& instance() {
        static LanguageManager inst;
        return inst;
    }

    Lang language() const { return lang_; }
    bool isVi()     const { return lang_ == Lang::VI; }

    void toggle() {
        lang_ = (lang_ == Lang::VI) ? Lang::EN : Lang::VI;
        for (auto& cb : callbacks_) cb();
    }

    // Widgets register a retranslation callback here.
    void addCallback(std::function<void()> cb) {
        callbacks_.push_back(std::move(cb));
    }

    // Core translation helper (UTF-8 literals).
    static const char* pick(const char* vi, const char* en) {
        return instance().isVi() ? vi : en;
    }

private:
    LanguageManager() = default;
    Lang lang_ = Lang::VI;
    std::vector<std::function<void()>> callbacks_;
};

// Convenience macro: returns a QString in the active language.
#define LM_TR(vi, en) QString::fromUtf8(LanguageManager::pick(vi, en))
