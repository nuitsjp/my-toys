using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using MyToys.Domain;
using NAudio.CoreAudioApi;

namespace MyToys.Infrastructure;

internal sealed class WindowsAudio : IAudio
{
    public (bool Muted, int Percent, string OutputName) ToggleMute()
    {
        using var devices = new MMDeviceEnumerator();
        using var output = devices.GetDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia);
        var volume = output.AudioEndpointVolume;
        volume.Mute = !volume.Mute;
        return (volume.Mute, VolumePercent(volume), output.FriendlyName);
    }

    public (bool Muted, int Percent, string OutputName) Adjust(int steps)
    {
        using var devices = new MMDeviceEnumerator();
        using var output = devices.GetDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia);
        const float stepSize = 0.01f;
        var volume = output.AudioEndpointVolume;
        volume.MasterVolumeLevelScalar = Math.Max(0, Math.Min(1, volume.MasterVolumeLevelScalar + steps * stepSize));
        if (volume.Mute)
        {
            volume.Mute = false;
        }
        return (volume.Mute, VolumePercent(volume), output.FriendlyName);
    }

    private static int VolumePercent(AudioEndpointVolume volume)
    {
        const float percent = 100;
        return (int)Math.Round(volume.MasterVolumeLevelScalar * percent);
    }

    public (string Id, string Name, bool Current)[] Outputs()
    {
        using var devices = new MMDeviceEnumerator();
        var outputs = new List<(string, string, bool)>();
        if (devices.HasDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia))
        {
            using var current = devices.GetDefaultAudioEndpoint(DataFlow.Render, Role.Multimedia);
            foreach (var device in devices.EnumerateAudioEndPoints(DataFlow.Render, DeviceState.Active))
            {
                using (device)
                {
                    outputs.Add((device.ID, device.FriendlyName, device.ID == current.ID));
                }
            }
        }
        return outputs.ToArray();
    }

    public (int Percent, bool Muted) SetOutput(string id)
    {
        var policy = (IPolicyConfig)(object)new PolicyConfig();
        try
        {
            policy.SetDefaultEndpoint(id, Role.Console);
            policy.SetDefaultEndpoint(id, Role.Multimedia);
        }
        finally
        {
            Marshal.ReleaseComObject(policy);
        }
        return GetVolume(id);
    }

    public (int Percent, bool Muted) GetVolume(string id)
    {
        using var devices = new MMDeviceEnumerator();
        using var output = devices.GetDevice(id);
        var volume = output.AudioEndpointVolume;
        return (VolumePercent(volume), volume.Mute);
    }

    [ComImport, Guid("870af99c-171d-4f9e-af0d-e63df40c2bc9")]
    private sealed class PolicyConfig { }

    // IPolicyConfig は非公開 COM。SetDefaultEndpoint より前のスロットは呼び出さない。
    [ComImport, Guid("f8679f50-850a-41cf-9c72-430f290290c8"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IPolicyConfig
    {
        void GetMixFormat();
        void GetDeviceFormat();
        void ResetDeviceFormat();
        void SetDeviceFormat();
        void GetProcessingPeriod();
        void SetProcessingPeriod();
        void GetShareMode();
        void SetShareMode();
        void GetPropertyValue();
        void SetPropertyValue();
        void SetDefaultEndpoint([MarshalAs(UnmanagedType.LPWStr)] string id, Role role);
    }
}
