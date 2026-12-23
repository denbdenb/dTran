#include "pch.h"
#include "HistoryManager.h"
#include "SettingsManager.h"
#include <fstream>
#include <sstream>
#include <winrt/Windows.Data.Json.h>

namespace dTranslate::Storage
{
    using namespace winrt::Windows::Data::Json;

    HistoryManager& HistoryManager::Instance()
    {
        static HistoryManager instance(SettingsManager::GetAppDataPath() / L"history.json");
        return instance;
    }

    HistoryManager::HistoryManager(std::filesystem::path historyFile)
        : m_historyFile(std::move(historyFile))
    {
        Load();
    }

    void HistoryManager::AddItem(HistoryItem const& item)
    {
        {
            std::lock_guard lock(m_stateMutex);
            m_items.insert(m_items.begin(), item);
            if (m_items.size() > MaxItems) m_items.resize(MaxItems);
            ++m_revision;
        }
        Save();
    }

    static std::wstring ToLowerUnicode(std::wstring const& str)
    {
        if (str.empty()) return L"";
        std::wstring lower(str.length(), L'\0');
        int len = LCMapStringEx(
            LOCALE_NAME_INVARIANT,
            LCMAP_LOWERCASE,
            str.c_str(),
            static_cast<int>(str.length()),
            &lower[0],
            static_cast<int>(lower.length()),
            nullptr, nullptr, 0);
        if (len > 0)
        {
            lower.resize(len);
            return lower;
        }
        lower = str;
        for (auto& c : lower) c = towlower(c);
        return lower;
    }

    std::vector<HistoryItem> HistoryManager::GetItems() const
    {
        std::lock_guard lock(m_stateMutex);
        return m_items;
    }

    std::vector<HistoryItem> HistoryManager::Search(std::wstring const& query) const
    {
        auto items = GetItems();
        if (query.empty()) return items;

        std::wstring lowerQuery = ToLowerUnicode(query);

        std::vector<std::wstring> tokens;
        std::wstringstream ss(lowerQuery);
        std::wstring tok;
        while (ss >> tok)
        {
            tokens.push_back(tok);
        }

        std::vector<HistoryItem> results;
        for (auto const& item : items)
        {
            std::wstring origLower = ToLowerUnicode(item.originalText);
            std::wstring transLower = ToLowerUnicode(item.translatedText);

            if (origLower.find(lowerQuery) != std::wstring::npos ||
                transLower.find(lowerQuery) != std::wstring::npos)
            {
                results.push_back(item);
                continue;
            }

            if (!tokens.empty())
            {
                bool allTokensMatch = true;
                std::wstring combined = origLower + L" " + transLower;
                for (auto const& t : tokens)
                {
                    if (combined.find(t) == std::wstring::npos)
                    {
                        allTokensMatch = false;
                        break;
                    }
                }
                if (allTokensMatch)
                {
                    results.push_back(item);
                }
            }
        }

        return results;
    }

    void HistoryManager::Clear()
    {
        {
            std::lock_guard lock(m_stateMutex);
            m_items.clear();
            ++m_revision;
        }
        Save();
    }

    void HistoryManager::Save()
    {
        // Take the snapshot only after acquiring the file lock, so an older
        // writer can never overwrite a newer snapshot.
        std::lock_guard fileLock(m_fileMutex);
        try
        {
            std::vector<HistoryItem> items;
            uint64_t revision;
            {
                std::lock_guard lock(m_stateMutex);
                items = m_items;
                revision = m_revision;
            }
            auto const& path = m_historyFile;
            JsonArray arr;
            for (auto const& item : items)
            {
                JsonObject obj;
                obj.SetNamedValue(L"timestamp", JsonValue::CreateStringValue(item.timestamp));
                obj.SetNamedValue(L"originalText", JsonValue::CreateStringValue(item.originalText));
                obj.SetNamedValue(L"translatedText", JsonValue::CreateStringValue(item.translatedText));
                obj.SetNamedValue(L"sourceLang", JsonValue::CreateStringValue(item.sourceLang));
                obj.SetNamedValue(L"targetLang", JsonValue::CreateStringValue(item.targetLang));
                obj.SetNamedValue(L"service", JsonValue::CreateStringValue(item.service));
                arr.Append(obj);
            }

            auto jsonStr = winrt::to_string(arr.Stringify());
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file << jsonStr;
            file.close();
            if (!file)
            {
                OutputDebugStringW(L"[dTran] Failed to save HistoryManager.\n");
                return;
            }
            std::lock_guard lock(m_stateMutex);
            m_savedRevision = revision;
        }
        catch (...)
        {
        }
    }

    void HistoryManager::Load()
    {
        std::lock_guard fileLock(m_fileMutex);
        uint64_t revision;
        {
            std::lock_guard lock(m_stateMutex);
            revision = m_revision;
            if (revision != m_savedRevision) return; // Never reload over unsaved changes.
        }
        try
        {
            auto const& path = m_historyFile;
            if (!std::filesystem::exists(path)) return;

            std::ifstream file(path, std::ios::binary);
            if (!file.is_open()) return;

            std::stringstream buffer;
            buffer << file.rdbuf();
            auto jsonStr = buffer.str();
            if (jsonStr.empty()) return;

            JsonArray arr;
            if (JsonArray::TryParse(winrt::to_hstring(jsonStr), arr))
            {
                std::vector<HistoryItem> loaded;
                for (uint32_t i = 0; i < arr.Size() && i < MaxItems; ++i)
                {
                    auto obj = arr.GetObjectAt(i);
                    HistoryItem item;
                    if (obj.HasKey(L"timestamp")) item.timestamp = obj.GetNamedString(L"timestamp").c_str();
                    if (obj.HasKey(L"originalText")) item.originalText = obj.GetNamedString(L"originalText").c_str();
                    if (obj.HasKey(L"translatedText")) item.translatedText = obj.GetNamedString(L"translatedText").c_str();
                    if (obj.HasKey(L"sourceLang")) item.sourceLang = obj.GetNamedString(L"sourceLang").c_str();
                    if (obj.HasKey(L"targetLang")) item.targetLang = obj.GetNamedString(L"targetLang").c_str();
                    if (obj.HasKey(L"service")) item.service = obj.GetNamedString(L"service").c_str();
                    loaded.push_back(std::move(item));
                }
                std::lock_guard lock(m_stateMutex);
                if (m_revision == revision)
                {
                    m_items = std::move(loaded);
                    m_savedRevision = ++m_revision;
                }
            }
        }
        catch (...)
        {
        }
    }
}
