#pragma once

#include <windows.h>
#include <objbase.h>
#include <objbase.h>

#include <string>
#include <string_view>

namespace vm_auto {

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { Reset(); }

    ComPtr(const ComPtr& other) : m_ptr(other.m_ptr) {
        if (m_ptr) {
            m_ptr->AddRef();
        }
    }

    ComPtr& operator=(const ComPtr& other) {
        if (this != &other) {
            Reset();
            m_ptr = other.m_ptr;
            if (m_ptr) {
                m_ptr->AddRef();
            }
        }
        return *this;
    }

    ComPtr(ComPtr&& other) noexcept : m_ptr(other.m_ptr) { other.m_ptr = nullptr; }

    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            Reset();
            m_ptr = other.m_ptr;
            other.m_ptr = nullptr;
        }
        return *this;
    }

    void Reset(T* ptr = nullptr) {
        T* old = m_ptr;
        m_ptr = ptr;
        if (old) {
            old->Release();
        }
    }

    T* Get() const { return m_ptr; }
    T** Put() {
        Reset();
        return &m_ptr;
    }
    T* operator->() const { return m_ptr; }
    explicit operator bool() const { return m_ptr != nullptr; }

private:
    T* m_ptr = nullptr;
};

class ComInitScope {
public:
    explicit ComInitScope(DWORD coInit = COINIT_MULTITHREADED);
    ~ComInitScope();

    ComInitScope(const ComInitScope&) = delete;
    ComInitScope& operator=(const ComInitScope&) = delete;

    bool Ok() const { return m_ok; }

private:
    bool m_shouldUninit = false;
    bool m_ok = false;
};

class SingleInstanceLock {
public:
    explicit SingleInstanceLock(const wchar_t* mutexName);
    ~SingleInstanceLock();

    SingleInstanceLock(const SingleInstanceLock&) = delete;
    SingleInstanceLock& operator=(const SingleInstanceLock&) = delete;

    bool Acquired() const { return m_acquired; }

private:
    HANDLE m_mutex = nullptr;
    bool m_acquired = false;
};

bool EnableEcoMode();

std::wstring TrimWide(std::wstring_view text);
std::wstring ToLowerWide(std::wstring_view text);
bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b);
bool ContainsIgnoreCase(std::wstring_view haystack, std::wstring_view needle);
std::wstring NormalizeDeviceName(std::wstring_view name);
std::wstring Utf8ToWide(std::string_view utf8);
std::string WideToUtf8(std::wstring_view wide);

}  // namespace vm_auto
