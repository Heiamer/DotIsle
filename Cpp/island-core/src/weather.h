#pragma once
#include "store.h"
#include <winrt/Windows.Web.Http.h>

namespace island {
class Weather {
    using Request = winrt::Windows::Foundation::IAsyncOperationWithProgress<winrt::hstring, winrt::Windows::Web::Http::HttpProgress>;
    Request pending{nullptr};
    Text city;
    Object reading{nullptr};
    ULONGLONG deadline = 0, next = 0, expires = 0;

    void cancel() noexcept {
        if (!pending) return;
        try { pending.Cancel(); } catch (...) {}
        pending = nullptr;
    }

    // Translate wttr.in's World Weather Online codes to the overview's WMO codes.
    static int condition(int code) {
        switch (code) {
        case 113: return 0;
        case 116: case 119: case 122: return 3;
        case 143: case 248: case 260: return 45;
        case 176: case 263: case 266: case 281: case 284: case 293: case 296:
        case 299: case 302: case 305: case 308: case 311: case 314: return 61;
        case 179: case 182: case 185: case 227: case 230: case 317: case 320:
        case 323: case 326: case 329: case 332: case 335: case 338: case 350:
        case 362: case 365: case 368: case 371: case 374: case 377: return 71;
        case 353: case 356: case 359: return 80;
        case 200: case 386: case 389: case 392: case 395: return 95;
        default: return -1;
        }
    }

    /// 每天的高低温，加上每三小时一档的温度与天气
    static Array dailyForecast(const Array& days) {
        Array result;
        for (auto entry : days) {
            auto day = entry.GetObject();
            auto date = field(day,L"date"), high = field(day,L"maxtempC"), low = field(day,L"mintempC");
            if (date.empty() || high.empty() || low.empty()) continue;
            Array hours;
            int noon = 0;
            for (auto slot : day.GetNamedArray(L"hourly",Array{})) {
                auto hour = slot.GetObject();
                auto temp = field(hour,L"tempC");
                if (temp.empty()) continue;
                const int at = _wtoi(field(hour,L"time").c_str()) / 100;
                const int code = condition(_wtoi(field(hour,L"weatherCode").c_str()));
                if (at == 12) noon = code;
                Object item;
                item.SetNamedValue(L"hour",num(at));
                item.SetNamedValue(L"temperature",num(_wtoi(temp.c_str())));
                item.SetNamedValue(L"code",num(code));
                hours.Append(item);
            }
            Object item;
            item.SetNamedValue(L"date",str(date));
            item.SetNamedValue(L"high",num(_wtoi(high.c_str())));
            item.SetNamedValue(L"low",num(_wtoi(low.c_str())));
            item.SetNamedValue(L"code",num(noon));
            item.SetNamedValue(L"hours",hours);
            result.Append(item);
        }
        return result;
    }

public:
    ~Weather() { cancel(); }
    static Object parse(const Text& name, const Object& root) {
        auto current = root.GetNamedArray(L"current_condition").GetObjectAt(0);
        auto temperature = [](const Text& text) {
            size_t end = 0;
            int degrees = std::stoi(text, &end);
            require(end == text.size() && degrees >= -100 && degrees <= 70, L"无效温度");
            return degrees;
        };
        Object result;
        result.SetNamedValue(L"city",str(name));
        result.SetNamedValue(L"temperature",num(temperature(field(current,L"temp_C"))));
        result.SetNamedValue(L"code",num(condition(_wtoi(field(current,L"weatherCode").c_str()))));
        for (auto [from, to] : {std::pair{L"FeelsLikeC", L"feelsLike"}, std::pair{L"humidity", L"humidity"}}) {
            if (auto text = field(current,from); !text.empty()) result.SetNamedValue(to,num(_wtoi(text.c_str())));
        }
        auto days = root.GetNamedArray(L"weather",Array{});
        if (auto forecast = dailyForecast(days); forecast.Size()) result.SetNamedValue(L"forecast",forecast);
        if (days.Size()) {
            auto today = days.GetObjectAt(0);
            auto astronomy = today.GetNamedArray(L"astronomy",Array{});
            if (astronomy.Size()) {
                for (auto key : {L"sunrise", L"sunset"}) result.SetNamedValue(key,str(field(astronomy.GetObjectAt(0),key)));
            }
            auto high = field(today,L"maxtempC"), low = field(today,L"mintempC");
            if (!high.empty() && !low.empty()) {
                result.SetNamedValue(L"high",num(temperature(high)));
                result.SetNamedValue(L"low",num(temperature(low)));
            }
        }
        return result;
    }

    void select(const Text& name, bool force = false) {
        if (name == city && !force) return;
        cancel();
        if (name != city) reading = nullptr;
        city = name;
        next = 0;
    }

    bool poll(ULONGLONG now, bool allowStart = true) {
        if (city.empty() || now < next || (!allowStart && !pending)) return false;
        try {
            if (!pending) {
                using namespace winrt::Windows::Foundation;
                winrt::Windows::Web::Http::HttpClient client;
                pending = client.GetStringAsync(Uri(L"https://wttr.in/" + Uri::EscapeComponent(city) + L"?format=j1"));
                deadline = now + 15000;
                return false;
            }
            if (pending.Status() == winrt::Windows::Foundation::AsyncStatus::Started && now < deadline) return false;
            require(pending.Status() == winrt::Windows::Foundation::AsyncStatus::Completed, L"天气请求失败");
            reading = parse(city, Object::Parse(pending.GetResults()));
            pending = nullptr;
            next = now + 15 * 60000;
            expires = now + 60 * 60000;
        } catch (...) {
            cancel();
            next = now + 2 * 60000;
            if (reading && now < expires) reading.SetNamedValue(L"stale",flag(true));
            else {
                reading = Object{};
                reading.SetNamedValue(L"city",str(city));
                reading.SetNamedValue(L"error",str(L"天气获取失败，将自动重试"));
            }
        }
        return true;
    }
    int temperature() const { return reading ? static_cast<int>(reading.GetNamedNumber(L"temperature",-999)) : -999; }
    int code() const { return reading ? static_cast<int>(reading.GetNamedNumber(L"code",-1)) : -1; }
    Object snapshot() const { return reading; }
};
}
