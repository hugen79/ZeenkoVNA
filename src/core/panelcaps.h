#pragma once
// What the Device panel may offer for the device that is (or is not) connected.
//
// The panel belongs to the *instrument in front of the user*: a nanoVNA, LiteVNA or LibreVNA has no
// simulator, no simulated DUT and cannot replay a Touchstone file as its own measurement, so those
// controls must disappear while one is connected (they come back when the link drops, which is how
// the simulator is started in the first place). A device that is still running its bootloader
// answers on the serial port but has no screen, no battery gauge and no clock.
//
// Kept here rather than in MainWindow so the rule is unit-testable without a GUI.
struct DevicePanelCaps {
    bool simulator = true;   // Simulator button, its DUT combo and the "LibreVNA demo" button
    bool simFile = true;     // "Import .s1p/.s2p (simulator)" and the imported-file line
    bool battery = true;     // "Read battery"
    bool screenshot = true;  // "Screenshot"
    bool clock = true;       // "Set clock"
};

// open            - a link is up
// simulator       - that link is the built-in simulator
// libreVna        - that link is a LibreVNA (no LCD, no RTC, no battery gauge)
// liveFirmware    - the device runs real firmware (not a bootloader, not flashing)
inline DevicePanelCaps devicePanelCaps(bool open, bool simulator, bool libreVna, bool liveFirmware)
{
    DevicePanelCaps caps;
    caps.simulator = !open || simulator;
    caps.simFile = !open || simulator;
    // Disconnected keeps the usual rows (they are disabled anyway) so the panel does not jump
    // around; a connected instrument keeps only the ones it really has.
    const bool instrument = !open || (liveFirmware && !libreVna);
    caps.battery = instrument;
    caps.screenshot = instrument;
    caps.clock = instrument;
    return caps;
}

// The "Electronic calibration..." entry drives a LibreCAL module through the VNA, so it needs both:
// without a running VNA there is nothing to sweep, and without a module there is nothing to drive.
// The entry itself stays visible at all times (it is how users discover the feature); only its
// enabled state follows what is actually available.
struct EcalCaps {
    bool visible = true;
    bool enabled = false;
};

inline EcalCaps ecalCaps(bool canSweep, bool modulePresent)
{
    return {true, canSweep && modulePresent};
}
