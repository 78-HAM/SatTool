#pragma once
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <algorithm>
#include <volk/volk.h>
#include <string.h>
#include "common/dsp/complex.h"
#include "dll_export.h"

namespace dsp
{
    // Default buffer sizes
    SATDUMP_DLL extern int STREAM_BUFFER_SIZE;
    SATDUMP_DLL extern int RING_BUF_SZ;

    /*
    Util function to create a volk aligned buffer
    */
    template <typename T>
    T *create_volk_buffer(int size, bool zero = true)
    {
        T *buffer = (T *)volk_malloc(size * sizeof(T), volk_get_alignment());
        if (zero)
            for (int i = 0; i < size; i++)
                buffer[i] = 0;
        return buffer;
    }

    template <class T>
    class stream
    {
    public:
        stream(int stream_size = STREAM_BUFFER_SIZE) : capacity(stream_size)
        {
            writeBuf = create_volk_buffer<T>(stream_size);
            readBuf = create_volk_buffer<T>(stream_size);

            for (int i = 0; i < stream_size; i++)
            {
                writeBuf[i] = 0;
                readBuf[i] = 0;
            }
        }

        ~stream()
        {
            volk_free(writeBuf);
            volk_free(readBuf);
        }

        bool swap(int size)
        {
            {
                // Wait to either swap or stop
                std::unique_lock<std::mutex> lck(swapMtx);
                swapCV.wait(lck, [this]
                            { return (canSwap || writerStop); });

                // If writer was stopped, abandon operation
                if (writerStop)
                {
                    return false;
                }

                // Swap buffers
                dataSize = size;
                T *temp = writeBuf;
                writeBuf = readBuf;
                readBuf = temp;
                canSwap = false;
            }

            // Notify reader that some data is ready
            {
                std::lock_guard<std::mutex> lck(rdyMtx);
                dataReady = true;
            }
            rdyCV.notify_all();

            return true;
        }

        int read()
        {
            // Wait for data to be ready or to be stopped
            std::unique_lock<std::mutex> lck(rdyMtx);
            rdyCV.wait(lck, [this]
                       { return (dataReady || readerStop); });

            return readerStop ? -1 : dataSize.load();
        }

        void flush()
        {
            // Clear data ready
            {
                std::lock_guard<std::mutex> lck(rdyMtx);
                dataReady = false;
            }

            // Notify writer that buffers can be swapped
            {
                std::lock_guard<std::mutex> lck(swapMtx);
                canSwap = true;
            }

            swapCV.notify_all();
        }

        void stopWriter()
        {
            {
                std::lock_guard<std::mutex> lck(swapMtx);
                writerStop = true;
            }
            swapCV.notify_all();
        }

        void clearWriteStop()
        {
            writerStop = false;
        }

        void stopReader()
        {
            {
                std::lock_guard<std::mutex> lck(rdyMtx);
                readerStop = true;
            }
            rdyCV.notify_all();
        }

        void clearReadStop() { readerStop = false; }
        int getDataSize() { return dataSize; }
        bool getReady()
        {
            std::lock_guard<std::mutex> lck(rdyMtx);
            return dataReady;
        }

        T *writeBuf;
        T *readBuf;

        int getCapacity() const { return capacity; }

    private:
        int capacity;
        std::mutex swapMtx;
        std::condition_variable swapCV;
        bool canSwap = true;

        std::mutex rdyMtx;
        std::condition_variable rdyCV;
        bool dataReady = false;

        std::atomic<bool> readerStop{false};
        std::atomic<bool> writerStop{false};

        std::atomic<int> dataSize{0};
    };

    template <class T>
    class RingBuffer
    {
    public:
        RingBuffer()
        {
        }

        RingBuffer(int maxLatency) { init(maxLatency); }

        ~RingBuffer()
        {
            if (size != 0)
                delete[] _buffer;
            size = 0;
        }

        void init(int maxLatency)
        {
            T *new_buffer = new T[RING_BUF_SZ];
            delete[] _buffer;
            size = RING_BUF_SZ;
            _buffer = new_buffer;
            _stopReader = false;
            _stopWriter = false;
            this->maxLatency = maxLatency;
            writec = 0;
            readc = 0;
            readable = 0;
            writable = size;
            memset((void *)_buffer, 0, size * sizeof(T));
        }

        int read(T *data, int len)
        {
            int dataRead = 0;
            int toRead = 0;
            while (dataRead < len)
            {
                toRead = std::min<int>(waitUntilReadable(), len - dataRead);
                if (toRead < 0)
                {
                    return -1;
                };

                if ((toRead + readc) > size)
                {
                    memcpy(&data[dataRead], &_buffer[readc], (size - readc) * sizeof(T));
                    memcpy(&data[dataRead + (size - readc)], &_buffer[0], (toRead - (size - readc)) * sizeof(T));
                }
                else
                {
                    memcpy(&data[dataRead], &_buffer[readc], toRead * sizeof(T));
                }

                dataRead += toRead;

                {
                    std::lock_guard<std::mutex> lock(state_mutex);
                    readable -= toRead;
                    writable += toRead;
                }
                readc = (readc + toRead) % size;
                canWriteVar.notify_one();
            }
            return len;
        }

        int readAndSkip(T *data, int len, int skip)
        {
            int dataRead = 0;
            int toRead = 0;
            while (dataRead < len)
            {
                toRead = std::min<int>(waitUntilReadable(), len - dataRead);
                if (toRead < 0)
                {
                    return -1;
                };

                if ((toRead + readc) > size)
                {
                    memcpy(&data[dataRead], &_buffer[readc], (size - readc) * sizeof(T));
                    memcpy(&data[dataRead + (size - readc)], &_buffer[0], (toRead - (size - readc)) * sizeof(T));
                }
                else
                {
                    memcpy(&data[dataRead], &_buffer[readc], toRead * sizeof(T));
                }

                dataRead += toRead;

                {
                    std::lock_guard<std::mutex> lock(state_mutex);
                    readable -= toRead;
                    writable += toRead;
                }
                readc = (readc + toRead) % size;
                canWriteVar.notify_one();
            }
            dataRead = 0;
            while (dataRead < skip)
            {
                toRead = std::min<int>(waitUntilReadable(), skip - dataRead);
                if (toRead < 0)
                {
                    return -1;
                };

                dataRead += toRead;

                {
                    std::lock_guard<std::mutex> lock(state_mutex);
                    readable -= toRead;
                    writable += toRead;
                }
                readc = (readc + toRead) % size;
                canWriteVar.notify_one();
            }
            return len;
        }

        int waitUntilReadable()
        {
            std::unique_lock<std::mutex> lock(state_mutex);
            canReadVar.wait(lock, [this] { return readable > 0 || _stopReader; });
            return _stopReader ? -1 : readable;
        }

        int getReadable(bool lock = true)
        {
            std::unique_lock<std::mutex> guard(state_mutex, std::defer_lock);
            if (lock)
                guard.lock();
            return readable;
        }

        int write(const T *data, int len)
        {
            int dataWritten = 0;
            int toWrite = 0;
            while (dataWritten < len)
            {
                toWrite = std::min<int>(waitUntilwritable(), len - dataWritten);
                if (toWrite < 0)
                {
                    return -1;
                };

                if ((toWrite + writec) > size)
                {
                    memcpy(&_buffer[writec], &data[dataWritten], (size - writec) * sizeof(T));
                    memcpy(&_buffer[0], &data[dataWritten + (size - writec)], (toWrite - (size - writec)) * sizeof(T));
                }
                else
                {
                    memcpy(&_buffer[writec], &data[dataWritten], toWrite * sizeof(T));
                }

                dataWritten += toWrite;

                {
                    std::lock_guard<std::mutex> lock(state_mutex);
                    readable += toWrite;
                    writable -= toWrite;
                }
                writec = (writec + toWrite) % size;

                canReadVar.notify_one();
            }
            return len;
        }

        int waitUntilwritable()
        {
            std::unique_lock<std::mutex> lock(state_mutex);
            canWriteVar.wait(lock, [this] { return getWritable(false) > 0 || _stopWriter; });
            return _stopWriter ? -1 : getWritable(false);
        }

        int getWritable(bool lock = true)
        {
            std::unique_lock<std::mutex> guard(state_mutex, std::defer_lock);
            if (lock)
                guard.lock();
            return std::max(0, std::min(writable, maxLatency - readable));
        }

        void stopReader()
        {
            {
                std::lock_guard<std::mutex> lock(state_mutex);
                _stopReader = true;
            }
            canReadVar.notify_one();
        }

        void stopWriter()
        {
            {
                std::lock_guard<std::mutex> lock(state_mutex);
                _stopWriter = true;
            }
            canWriteVar.notify_one();
        }

        bool getReadStop() { return _stopReader.load(); }
        bool getWriteStop() { return _stopWriter.load(); }
        void clearReadStop() { _stopReader = false; }
        void clearWriteStop() { _stopWriter = false; }
        void setMaxLatency(int maxLatency)
        {
            {
                std::lock_guard<std::mutex> lock(state_mutex);
                this->maxLatency = maxLatency;
            }
            canWriteVar.notify_one();
        }

    private:
        T *_buffer = nullptr;
        int size = 0;
        int readc;
        int writec;
        int readable;
        int writable;
        int maxLatency;
        std::atomic<bool> _stopReader{false};
        std::atomic<bool> _stopWriter{false};
        std::mutex state_mutex;
        std::condition_variable canReadVar;
        std::condition_variable canWriteVar;
    };
};
