#pragma once
#include <string>
#include <vector>
#include <filesystem>
#include <mutex>
#include <cstdint>

namespace dTranslate::Storage
{
    struct HistoryItem
    {
        std::wstring timestamp;
        std::wstring originalText;
        std::wstring translatedText;
        std::wstring sourceLang;
        std::wstring targetLang;
        std::wstring service;
    };

    class HistoryManager
    {
    public:
        static HistoryManager& Instance();
        explicit HistoryManager(std::filesystem::path historyFile);

        std::vector<HistoryItem> GetItems() const;
        std::vector<HistoryItem> Search(std::wstring const& query) const;
        void AddItem(HistoryItem const& item);
        void Clear();
        void Save();
        void Load();

    private:
        std::filesystem::path m_historyFile;
        static constexpr size_t MaxItems = 50;
        std::vector<HistoryItem> m_items;
        mutable std::mutex m_stateMutex;
        std::mutex m_fileMutex;
        uint64_t m_revision{ 0 };
        uint64_t m_savedRevision{ 0 };
    };
}
