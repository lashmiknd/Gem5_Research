#include "mem/ruby/network/garnet/SimplePredictor.hh"
#include <numeric>
#include <algorithm>

namespace gem5
{
namespace ruby
{
namespace garnet
{

SimplePredictor::SimplePredictor(int window_size, int sample_interval)
  : m_window_size(window_size), m_sample_interval(sample_interval), m_tick_counter(0)
{
}

bool
SimplePredictor::tick_and_check()
{
    m_tick_counter++;
    if (m_tick_counter >= m_sample_interval) {
        m_tick_counter = 0;
        return true;
    }
    return false;
}

uint8_t
SimplePredictor::predict_congestion(const uint8_t history[], int len)
{
    if (len <= 0)
        return 0;
    // Simple moving average of the history values (0..100)
    uint32_t sum = 0;
    for (int i = 0; i < len; ++i)
        sum += history[i];
    uint8_t avg = static_cast<uint8_t>(sum / static_cast<uint32_t>(len));
    return avg;
}

float
SimplePredictor::predict_aging(const uint8_t history[], int len)
{
    if (len <= 0)
        return 0.0f;
    // Normalize average activity (0..100) to 0..1
    uint32_t sum = 0;
    for (int i = 0; i < len; ++i)
        sum += history[i];
    float avg = static_cast<float>(sum) / static_cast<float>(len);
    return std::min(1.0f, avg / 100.0f);
}

} // namespace garnet
} // namespace ruby
} // namespace gem5

