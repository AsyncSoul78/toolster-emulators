// SPDX-License-Identifier: GPL-2.0-or-later
// gc-webgpu: a Dolphin input device ("Web/0/Pad") whose buttons are read from shared memory that
// the page fills in from the keyboard / on-screen buttons.
#include <memory>
#include <string>

#include "InputCommon/ControllerInterface/ControllerInterface.h"
#include "InputCommon/ControllerInterface/CoreDevice.h"

#include "shared.h"

namespace
{
const char* const s_names[gcw::PAD_COUNT] = {"A",  "B",  "X",  "Y",  "Z",  "Start", "L",
                                             "R",  "DU", "DD", "DL", "DR", "MU",    "MD",
                                             "ML", "MR", "CU", "CD", "CL", "CR", "LA", "RA"};

class WebPad final : public ciface::Core::Device
{
public:
  class Button final : public Input
  {
  public:
    Button(const float* values, int index) : m_values(values), m_index(index) {}
    std::string GetName() const override { return s_names[m_index]; }
    ControlState GetState() const override { return m_values[m_index]; }

  private:
    const float* m_values;
    int m_index;
  };
  class Motor final : public Output
  {
  public:
    explicit Motor(int port) : m_bit(1u << port) {}
    std::string GetName() const override { return "Motor"; }
    void SetState(ControlState state) override
    {
      if (state > 0.1)
        gcw::g_shared.rumble.fetch_or(m_bit);
      else
        gcw::g_shared.rumble.fetch_and(~m_bit);
    }

  private:
    uint32_t m_bit;
  };

  explicit WebPad(int port)
  {
    const float* values = port == 0 ? gcw::g_shared.pad : gcw::g_shared.pad_more[port - 1];
    for (int i = 0; i < gcw::PAD_COUNT; i++)
      AddInput(new Button(values, i));
    AddOutput(new Motor(port));
  }
  std::string GetName() const override { return "Pad"; }
  std::string GetSource() const override { return "Web"; }
};
}  // namespace

namespace gcw
{
// Devices get their number in the order they are added, so all four are added together: Web/0/Pad .. Web/3/Pad.
void RegisterWebPads()
{
  for (const std::string& s : g_controller_interface.GetAllDeviceStrings())
  {
    if (s == "Web/0/Pad")
      return;
  }
  for (int port = 0; port < 4; port++)
    g_controller_interface.AddDevice(std::make_shared<WebPad>(port));
}
}  // namespace gcw
