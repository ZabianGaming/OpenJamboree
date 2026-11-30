// Controllers on the start screen through XInput (Xbox pads, and others through Steam Input or DS4Windows): the
// D-pad or left stick moves, A selects, B goes back, LB/RB switch tabs. Held directions repeat.
using System.Runtime.InteropServices;

namespace OpenJamboree;

public enum Nav { None, Up, Down, Left, Right, Ok, Back, PrevTab, NextTab }

public sealed class Pad
{
    [StructLayout(LayoutKind.Sequential)]
    struct Gamepad { public ushort Buttons; public byte LeftTrigger, RightTrigger; public short LX, LY, RX, RY; }
    [StructLayout(LayoutKind.Sequential)]
    struct State { public uint Packet; public Gamepad Pad; }
    [StructLayout(LayoutKind.Sequential)]
    struct Battery { public byte Type, Level; }

    [DllImport("xinput1_4.dll", EntryPoint = "XInputGetState")] static extern uint GetState14(uint i, out State s);
    [DllImport("xinput9_1_0.dll", EntryPoint = "XInputGetState")] static extern uint GetState91(uint i, out State s);
    [DllImport("xinput1_4.dll", EntryPoint = "XInputGetBatteryInformation")] static extern uint GetBattery(uint i, byte devType, out Battery b);

    bool use91, broken;
    ushort lastHeld;
    Nav repeatNav; long repeatAt;

    public int Connected { get; private set; }
    /// <summary>0 empty .. 3 full, -1 wired or unknown: the first controller's battery.</summary>
    public int BatteryLevel { get; private set; } = -1;

    uint Read(uint i, out State s)
    {
        s = default;
        if (broken) return 1167;
        try { return use91 ? GetState91(i, out s) : GetState14(i, out s); }
        catch (DllNotFoundException) { if (!use91) { use91 = true; return Read(i, out s); } broken = true; return 1167; }
        catch (EntryPointNotFoundException) { broken = true; return 1167; }
    }

    /// <summary>Called about 60 times a second: the navigation step this poll produced, if any.</summary>
    public Nav Poll()
    {
        int n = 0; ushort held = 0; bool first = true;
        for (uint i = 0; i < 4; i++) {
            if (Read(i, out var s) != 0) continue;
            n++;
            ushort b = s.Pad.Buttons;
            const int dz = 16000;
            if (s.Pad.LY > dz) b |= 0x1; if (s.Pad.LY < -dz) b |= 0x2;
            if (s.Pad.LX < -dz) b |= 0x4; if (s.Pad.LX > dz) b |= 0x8;
            held |= b;
            if (first) {
                first = false;
                try { BatteryLevel = !use91 && GetBattery(i, 0, out var bat) == 0 && (bat.Type == 2 || bat.Type == 3) ? bat.Level : -1; }
                catch { BatteryLevel = -1; }
            }
        }
        Connected = n;
        ushort pressed = (ushort)(held & ~lastHeld);
        lastHeld = held;
        long now = Environment.TickCount64;
        Nav dir = (held & 0x1) != 0 ? Nav.Up : (held & 0x2) != 0 ? Nav.Down : (held & 0x4) != 0 ? Nav.Left : (held & 0x8) != 0 ? Nav.Right : Nav.None;
        if ((pressed & 0x1000) != 0) return Nav.Ok;          // A
        if ((pressed & 0x2000) != 0) return Nav.Back;        // B
        if ((pressed & 0x0100) != 0) return Nav.PrevTab;     // LB
        if ((pressed & 0x0200) != 0) return Nav.NextTab;     // RB
        if (dir == Nav.None) { repeatNav = Nav.None; return Nav.None; }
        if (dir != repeatNav) { repeatNav = dir; repeatAt = now + 400; return dir; }
        if (now >= repeatAt) { repeatAt = now + 120; return dir; }
        return Nav.None;
    }
}
