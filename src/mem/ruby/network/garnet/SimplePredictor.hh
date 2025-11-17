#ifndef __GARNET_SIMPLE_PREDICTOR_HH__
#define __GARNET_SIMPLE_PREDICTOR_HH__

#include <cstdint>
#include <cstddef>

namespace gem5
{
namespace ruby
{
namespace garnet
{
class SimplePredictor
{
  public:
    // window_size: number of history samples (e.g., 10)
    // sample_interval: how often to run prediction (in router wakeup ticks)
    SimplePredictor(int window_size = 10, int sample_interval = 5);

    // Predict congestion percent in 0..100 based on uint8_t history
    uint8_t predict_congestion(const uint8_t history[], int len);

    // Predict aging as probability 0..1 based on uint8_t history
    float predict_aging(const uint8_t history[], int len);

    // Internal counter; returns true if prediction should run this tick
    bool tick_and_check();

  private:
    int m_window_size;
    int m_sample_interval;
    int m_tick_counter;
};

} // namespace garnet
} // namespace ruby
} // namespace gem5

#endif // __GARNET_SIMPLE_PREDICTOR_HH__
