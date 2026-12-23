// Decodes MP3/WAV audio from Steam Portal VPKs into 16kHz mono s16 streaming .p3b files
// using Windows Media Foundation (mfplat.dll + mfreadwrite.dll, built into Windows 7/8/10/11).
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

namespace Portal3DS
{
    public static class MusicConverter
    {
        const uint MF_VERSION = 0x00020070;
        const int MF_SOURCE_READER_FIRST_AUDIO_STREAM = unchecked((int)0xFFFFFFFD);

        static readonly Guid MF_MT_MAJOR_TYPE = new Guid("48eba18e-f8c9-4687-bf11-0a74c9f96a8f");
        static readonly Guid MF_MT_SUBTYPE = new Guid("f7e34c9a-42e8-4714-b74b-cb29d72c35e5");
        static readonly Guid MFMediaType_Audio = new Guid("73647561-0000-0010-8000-00aa00389b71");
        static readonly Guid MFAudioFormat_PCM = new Guid("00000001-0000-0010-8000-00aa00389b71");
        static readonly Guid MF_MT_AUDIO_NUM_CHANNELS = new Guid("37e48bf5-645e-4c5b-89de-ada9e29b696a");
        static readonly Guid MF_MT_AUDIO_SAMPLES_PER_SECOND = new Guid("5faeeae7-0290-4c31-9e8a-c534f68d9dba");
        static readonly Guid MF_MT_AUDIO_BITS_PER_SAMPLE = new Guid("f2deb57f-40fa-4764-aa33-ed4f2d1ff669");

        [DllImport("mfplat.dll")] static extern int MFStartup(uint version, uint flags);
        [DllImport("mfplat.dll")] static extern int MFShutdown();
        [DllImport("mfplat.dll")] static extern int MFCreateMediaType(out IMFMediaType ppMFType);
        [DllImport("mfreadwrite.dll", CharSet = CharSet.Unicode)]
        static extern int MFCreateSourceReaderFromURL(string url, IntPtr attributes, out IMFSourceReader reader);

        [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("2cd2d921-c447-44a7-a13c-4adabfc247e3")]
        interface IMFAttributes
        {
            void _GetItem(); void _GetItemType(); void _CompareItem(); void _Compare();
            int GetUINT32([In] ref Guid guidKey, out uint punValue);
            void _GetUINT64(); void _GetDouble(); void _GetGUID(); void _GetStringLength(); void _GetString();
            void _GetAllocatedString(); void _GetBlobSize(); void _GetBlob(); void _GetAllocatedBlob(); void _GetUnknown();
            void _SetItem(); void _DeleteItem(); void _DeleteAllItems();
            int SetUINT32([In] ref Guid guidKey, uint unValue);
            void _SetUINT64(); void _SetDouble();
            int SetGUID([In] ref Guid guidKey, [In] ref Guid guidValue);
        }

        [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("44ae0fa8-ea31-4109-8d2e-4cae4997c555")]
        interface IMFMediaType : IMFAttributes { }

        [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("045fa593-8799-42b8-bc8d-8968c6453507")]
        interface IMFMediaBuffer
        {
            int Lock(out IntPtr ppbBuffer, out int pcbMaxLength, out int pcbCurrentLength);
            int Unlock();
        }

        [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("c40a00f2-b93a-4d80-ae8c-5a1c634f58e4")]
        interface IMFSample
        {
            void _GetItem(); void _GetItemType(); void _CompareItem(); void _Compare();
            void _GetUINT32(); void _GetUINT64(); void _GetDouble(); void _GetGUID(); void _GetStringLength(); void _GetString();
            void _GetAllocatedString(); void _GetBlobSize(); void _GetBlob(); void _GetAllocatedBlob(); void _GetUnknown();
            void _SetItem(); void _DeleteItem(); void _DeleteAllItems();
            void _SetUINT32(); void _SetUINT64(); void _SetDouble(); void _SetGUID(); void _SetString(); void _SetBlob(); void _SetUnknown();
            void _LockStore(); void _UnlockStore(); void _GetCount(); void _GetItemByIndex(); void _CopyAllItems();
            void _GetSampleFlags(); void _SetSampleFlags(); void _GetSampleTime(); void _SetSampleTime();
            void _GetSampleDuration(); void _SetSampleDuration(); void _GetBufferCount(); void _GetBufferByIndex();
            int ConvertToContiguousBuffer(out IMFMediaBuffer ppBuffer);
        }

        [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("70ae66f2-c809-4e4f-8915-bdcb406b7993")]
        interface IMFSourceReader
        {
            void _GetStreamSelection();
            int SetStreamSelection(int dwStreamIndex, [MarshalAs(UnmanagedType.Bool)] bool fSelected);
            void _GetNativeMediaType();
            int GetCurrentMediaType(int dwStreamIndex, out IMFMediaType ppMediaType);
            int SetCurrentMediaType(int dwStreamIndex, IntPtr pdwReserved, IMFMediaType pMediaType);
            void _SetCurrentPosition();
            int ReadSample(int dwStreamIndex, int dwControlFlags, out int pdwActualStreamIndex, out int pdwStreamFlags, out long pllTimestamp, out IMFSample ppSample);
        }

        static bool mfStarted;

        public static short[] DecodeToMonoS16(byte[] audioBytes, string ext, int outRate)
        {
            if (audioBytes == null || audioBytes.Length < 64) return null;
            if (string.IsNullOrEmpty(ext)) ext = ".mp3";
            string tmp = Path.Combine(Path.GetTempPath(), "p3ds_aud_" + Guid.NewGuid().ToString("N") + ext);
            try
            {
                File.WriteAllBytes(tmp, audioBytes);
                if (!mfStarted) { MFStartup(MF_VERSION, 0); mfStarted = true; }

                IMFSourceReader reader;
                int hr = MFCreateSourceReaderFromURL(tmp, IntPtr.Zero, out reader);
                if (hr < 0 || reader == null) return null;
                try
                {
                    reader.SetStreamSelection(unchecked((int)0xFFFFFFFE), false);
                    reader.SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, true);

                    IMFMediaType pcmType;
                    hr = MFCreateMediaType(out pcmType);
                    if (hr < 0) return null;
                    Guid maj = MFMediaType_Audio, sub = MFAudioFormat_PCM;
                    Guid kMaj = MF_MT_MAJOR_TYPE, kSub = MF_MT_SUBTYPE;
                    Guid kCh = MF_MT_AUDIO_NUM_CHANNELS, kRate = MF_MT_AUDIO_SAMPLES_PER_SECOND, kBits = MF_MT_AUDIO_BITS_PER_SAMPLE;
                    pcmType.SetGUID(ref kMaj, ref maj);
                    pcmType.SetGUID(ref kSub, ref sub);
                    pcmType.SetUINT32(ref kBits, 16);
                    hr = reader.SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, IntPtr.Zero, pcmType);
                    Marshal.ReleaseComObject(pcmType);
                    if (hr < 0) return null;

                    IMFMediaType curType;
                    reader.GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, out curType);
                    uint srcCh = 1, srcRate = 44100;
                    curType.GetUINT32(ref kCh, out srcCh);
                    curType.GetUINT32(ref kRate, out srcRate);
                    Marshal.ReleaseComObject(curType);
                    if (srcCh < 1) srcCh = 1;
                    if (srcRate < 8000) srcRate = 44100;

                    var pcm = new MemoryStream();
                    while (true)
                    {
                        int stIdx, stFlags; long ts; IMFSample sample;
                        hr = reader.ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, out stIdx, out stFlags, out ts, out sample);
                        if (hr < 0 || (stFlags & 2) != 0) break;
                        if (sample == null) continue;
                        IMFMediaBuffer buf;
                        if (sample.ConvertToContiguousBuffer(out buf) >= 0 && buf != null)
                        {
                            IntPtr ptr; int maxLen, curLen;
                            if (buf.Lock(out ptr, out maxLen, out curLen) >= 0 && curLen > 0)
                            {
                                var chunk = new byte[curLen];
                                Marshal.Copy(ptr, chunk, 0, curLen);
                                pcm.Write(chunk, 0, curLen);
                                buf.Unlock();
                            }
                            Marshal.ReleaseComObject(buf);
                        }
                        Marshal.ReleaseComObject(sample);
                    }

                    byte[] raw = pcm.ToArray();
                    int srcFrames = raw.Length / (int)(2 * srcCh);
                    if (srcFrames < 32) return null;

                    var mono = new short[srcFrames];
                    for (int i = 0; i < srcFrames; i++)
                    {
                        int sum = 0;
                        int bo = i * (int)srcCh * 2;
                        for (int c = 0; c < srcCh; c++) sum += BitConverter.ToInt16(raw, bo + c * 2);
                        mono[i] = (short)(sum / (int)srcCh);
                    }

                    int outFrames = (int)((long)srcFrames * outRate / srcRate);
                    if (outFrames < 16) return null;
                    var res = new short[outFrames];
                    for (int i = 0; i < outFrames; i++)
                    {
                        int s0 = (int)((long)i * srcRate / outRate);
                        int s1 = (int)((long)(i + 1) * srcRate / outRate);
                        if (s1 <= s0) s1 = s0 + 1;
                        if (s1 > srcFrames) s1 = srcFrames;
                        int sum = 0, cnt = 0;
                        for (int k = s0; k < s1; k++) { sum += mono[k]; cnt++; }
                        res[i] = (short)(cnt > 0 ? sum / cnt : 0);
                    }
                    return res;
                }
                finally { Marshal.ReleaseComObject(reader); }
            }
            catch { return null; }
            finally { try { if (File.Exists(tmp)) File.Delete(tmp); } catch { } }
        }

        public static bool ConvertToP3B(byte[] audioBytes, string ext, string outPath)
        {
            if (audioBytes == null || audioBytes.Length < 64) return false;
            string tmp = Path.Combine(Path.GetTempPath(), "p3ds_bgm_" + Guid.NewGuid().ToString("N") + ext);
            try
            {
                File.WriteAllBytes(tmp, audioBytes);
                if (!mfStarted) { MFStartup(MF_VERSION, 0); mfStarted = true; }

                IMFSourceReader reader;
                int hr = MFCreateSourceReaderFromURL(tmp, IntPtr.Zero, out reader);
                if (hr < 0 || reader == null) return false;
                try
                {
                    reader.SetStreamSelection(unchecked((int)0xFFFFFFFE), false); // MF_SOURCE_READER_ALL_STREAMS
                    reader.SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, true);

                    IMFMediaType pcmType;
                    hr = MFCreateMediaType(out pcmType);
                    if (hr < 0) return false;
                    Guid maj = MFMediaType_Audio, sub = MFAudioFormat_PCM;
                    Guid kMaj = MF_MT_MAJOR_TYPE, kSub = MF_MT_SUBTYPE;
                    Guid kCh = MF_MT_AUDIO_NUM_CHANNELS, kRate = MF_MT_AUDIO_SAMPLES_PER_SECOND, kBits = MF_MT_AUDIO_BITS_PER_SAMPLE;
                    pcmType.SetGUID(ref kMaj, ref maj);
                    pcmType.SetGUID(ref kSub, ref sub);
                    pcmType.SetUINT32(ref kBits, 16);
                    hr = reader.SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, IntPtr.Zero, pcmType);
                    Marshal.ReleaseComObject(pcmType);
                    if (hr < 0) return false;

                    IMFMediaType curType;
                    reader.GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, out curType);
                    uint srcCh = 2, srcRate = 44100;
                    curType.GetUINT32(ref kCh, out srcCh);
                    curType.GetUINT32(ref kRate, out srcRate);
                    Marshal.ReleaseComObject(curType);
                    if (srcCh < 1) srcCh = 1;
                    if (srcRate < 8000) srcRate = 44100;

                    var pcm = new MemoryStream();
                    while (true)
                    {
                        int stIdx, stFlags; long ts; IMFSample sample;
                        hr = reader.ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, out stIdx, out stFlags, out ts, out sample);
                        if (hr < 0 || (stFlags & 2) != 0) break; // MF_SOURCE_READERF_ENDOFSTREAM = 2
                        if (sample == null) continue;
                        IMFMediaBuffer buf;
                        if (sample.ConvertToContiguousBuffer(out buf) >= 0 && buf != null)
                        {
                            IntPtr ptr; int maxLen, curLen;
                            if (buf.Lock(out ptr, out maxLen, out curLen) >= 0 && curLen > 0)
                            {
                                var chunk = new byte[curLen];
                                Marshal.Copy(ptr, chunk, 0, curLen);
                                pcm.Write(chunk, 0, curLen);
                                buf.Unlock();
                            }
                            Marshal.ReleaseComObject(buf);
                        }
                        Marshal.ReleaseComObject(sample);
                    }

                    byte[] raw = pcm.ToArray();
                    int srcFrames = raw.Length / (int)(2 * srcCh);
                    if (srcFrames < 100) return false;

                    // Downmix to mono + resample to 16000 Hz signed 16-bit PCM
                    const int outRate = 16000;
                    int outFrames = (int)((long)srcFrames * outRate / srcRate);
                    Directory.CreateDirectory(Path.GetDirectoryName(outPath));
                    using (var fs = File.Create(outPath))
                    using (var bw = new BinaryWriter(fs))
                    {
                        bw.Write(Encoding.ASCII.GetBytes("P3B1"));
                        bw.Write(outRate);
                        bw.Write(outFrames);
                        for (int i = 0; i < outFrames; i++)
                        {
                            int sIdx = (int)((long)i * srcRate / outRate);
                            if (sIdx >= srcFrames) sIdx = srcFrames - 1;
                            int sum = 0;
                            int bo = sIdx * (int)srcCh * 2;
                            for (int c = 0; c < srcCh; c++) sum += BitConverter.ToInt16(raw, bo + c * 2);
                            bw.Write((short)(sum / (int)srcCh));
                        }
                    }
                    return true;
                }
                finally { Marshal.ReleaseComObject(reader); }
            }
            catch { return false; }
            finally { try { if (File.Exists(tmp)) File.Delete(tmp); } catch { } }
        }
    }
}
