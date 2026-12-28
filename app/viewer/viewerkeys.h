#pragma once
#include <array>
#include <cstdint>
#include <deque>

// Physical shortcuts exist only for a live view-only session. Dispatch happens
// on the stream loop, never inside a window procedure.
class ViewerKeys
{
public:
    ViewerKeys() = default;
    ~ViewerKeys() { release(); }
    ViewerKeys(const ViewerKeys&) = delete;
    ViewerKeys& operator=(const ViewerKeys&) = delete;
    bool acquire();
    void release();
    void push(int number);
    int take();
    bool registered(int number) const;
    static const char* action(int number);

private:
    void* m_Handle = nullptr;
    std::array<bool, 6> m_Registered{};
    std::deque<int> m_Events;
};
