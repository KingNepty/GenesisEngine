/// @file String.cpp
/// @brief Implementation of the allocator-aware owning String type.

#include <Genesis/Core/String/String.h>
#include <Genesis/Core/Memory/Allocator.h>

#include <cstring>

namespace Genesis
{

// ── Minimum capacity for non-empty strings ──────────────────────────────────

static constexpr usize kMinStringCapacity = 16;

// ── Construction / Destruction ──────────────────────────────────────────────

String::String(Core::Memory::Allocator* allocator)
    : m_allocator(allocator)
    , m_data(nullptr)
    , m_length(0)
    , m_capacity(0)
{
    GEN_ASSERT(allocator != nullptr, "String — allocator must not be null");
}

String::String(Core::Memory::Allocator* allocator, const char* cstr)
    : m_allocator(allocator)
    , m_data(nullptr)
    , m_length(0)
    , m_capacity(0)
{
    GEN_ASSERT(allocator != nullptr, "String — allocator must not be null");
    if (cstr)
    {
        usize len = std::strlen(cstr);
        if (len > 0)
        {
            Grow(len);
            std::memcpy(m_data, cstr, len);
            m_data[len] = '\0';
            m_length = len;
        }
    }
}

String::String(Core::Memory::Allocator* allocator, const char* data, usize length)
    : m_allocator(allocator)
    , m_data(nullptr)
    , m_length(0)
    , m_capacity(0)
{
    GEN_ASSERT(allocator != nullptr, "String — allocator must not be null");
    if (data && length > 0)
    {
        Grow(length);
        std::memcpy(m_data, data, length);
        m_data[length] = '\0';
        m_length = length;
    }
}

String::String(Core::Memory::Allocator* allocator, StringView view)
    : m_allocator(allocator)
    , m_data(nullptr)
    , m_length(0)
    , m_capacity(0)
{
    GEN_ASSERT(allocator != nullptr, "String — allocator must not be null");
    if (view.Data() && view.Length() > 0)
    {
        Grow(view.Length());
        std::memcpy(m_data, view.Data(), view.Length());
        m_data[view.Length()] = '\0';
        m_length = view.Length();
    }
}

String::~String()
{
    if (m_data)
    {
        m_allocator->Deallocate(m_data);
    }
}

// ── Move Operations ─────────────────────────────────────────────────────────

String::String(String&& other) noexcept
    : m_allocator(other.m_allocator)
    , m_data(other.m_data)
    , m_length(other.m_length)
    , m_capacity(other.m_capacity)
{
    other.m_data     = nullptr;
    other.m_length   = 0;
    other.m_capacity = 0;
}

String& String::operator=(String&& other) noexcept
{
    if (this != &other)
    {
        if (m_data)
        {
            m_allocator->Deallocate(m_data);
        }

        m_allocator = other.m_allocator;
        m_data      = other.m_data;
        m_length    = other.m_length;
        m_capacity  = other.m_capacity;

        other.m_data     = nullptr;
        other.m_length   = 0;
        other.m_capacity = 0;
    }
    return *this;
}

// ── Clone ───────────────────────────────────────────────────────────────────

String String::Clone(Core::Memory::Allocator* allocator) const
{
    return String(allocator, StringView(m_data, m_length));
}

// ── Capacity ────────────────────────────────────────────────────────────────

void String::Reserve(usize minCapacity)
{
    if (minCapacity <= m_capacity)
    {
        return;
    }
    Grow(minCapacity);
}

// ── Modifiers ───────────────────────────────────────────────────────────────

void String::PushBack(char ch)
{
    if (m_length >= m_capacity)
    {
        Grow(m_length + 1);
    }
    m_data[m_length] = ch;
    ++m_length;
    m_data[m_length] = '\0';
}

void String::Append(StringView view)
{
    if (view.IsEmpty())
    {
        return;
    }
    Append(view.Data(), view.Length());
}

void String::Append(const char* cstr)
{
    if (!cstr)
    {
        return;
    }
    Append(cstr, std::strlen(cstr));
}

void String::Append(const char* data, usize length)
{
    if (!data || length == 0)
    {
        return;
    }

    usize newLength = m_length + length;
    if (newLength > m_capacity)
    {
        Grow(newLength);
    }

    std::memcpy(m_data + m_length, data, length);
    m_length = newLength;
    m_data[m_length] = '\0';
}

void String::Clear()
{
    m_length = 0;
    if (m_data)
    {
        m_data[0] = '\0';
    }
}

void String::Resize(usize count, char fill)
{
    if (count > m_capacity)
    {
        Grow(count);
    }

    if (count > m_length)
    {
        std::memset(m_data + m_length, fill, count - m_length);
    }

    m_length = count;
    if (m_data)
    {
        m_data[m_length] = '\0';
    }
}

// ── Internal ────────────────────────────────────────────────────────────────

void String::Grow(usize minCapacity)
{
    usize newCapacity = (m_capacity == 0) ? kMinStringCapacity : m_capacity * 2;
    while (newCapacity < minCapacity)
    {
        newCapacity *= 2;
    }

    // Allocate new buffer (capacity + 1 for null terminator)
    char* newData = static_cast<char*>(
        m_allocator->Allocate(newCapacity + 1, alignof(char)));
    GEN_ASSERT(newData != nullptr, "String::Grow — allocation failed");

    // Copy existing data
    if (m_data && m_length > 0)
    {
        std::memcpy(newData, m_data, m_length);
    }
    newData[m_length] = '\0';

    // Free old buffer
    if (m_data)
    {
        m_allocator->Deallocate(m_data);
    }

    m_data     = newData;
    m_capacity = newCapacity;
}

} // namespace Genesis
