#pragma once

#include "core/module.h"
#include <cstring>

class SoftSymbolReader
{
private:
    std::istream &data_in;
    std::shared_ptr<dsp::RingBuffer<uint8_t>> &input_fifo;
    ModuleDataType &input_data_type;
    bool convert_from_hard = false;

    int tmp_hard_buff_pos = 0;
    int tmp_hard_buff_size = 0;
    uint8_t *tmp_hard_buff;

    int readMore()
    {
        if (input_data_type == DATA_FILE)
        {
            data_in.read((char *)tmp_hard_buff, 1024);
            tmp_hard_buff_size = static_cast<int>(data_in.gcount());
        }
        else
            tmp_hard_buff_size = input_fifo->read((uint8_t *)tmp_hard_buff, 1024);
        tmp_hard_buff_pos = 0;
        return tmp_hard_buff_size;
    }

public:
    SoftSymbolReader(std::istream &data_in,
                     std::shared_ptr<dsp::RingBuffer<uint8_t>> &input_fifo,
                     ModuleDataType &input_data_type,
                     nlohmann::json &params)
        : data_in(data_in), input_fifo(input_fifo), input_data_type(input_data_type)
    {
        if (params.contains("hard_symbols"))
            convert_from_hard = params["hard_symbols"];

        if (convert_from_hard)
            tmp_hard_buff = new uint8_t[1024];
    }

    ~SoftSymbolReader()
    {
        if (convert_from_hard)
            delete[] tmp_hard_buff;
    }

    inline int readSoftSymbols(int8_t *buffer, int length)
    {
        int symbols_read = 0;
        if (convert_from_hard)
        {
            while (symbols_read < length)
            {
                if (tmp_hard_buff_pos >= tmp_hard_buff_size * 8 && readMore() <= 0)
                    break;

                uint8_t bit = (tmp_hard_buff[tmp_hard_buff_pos / 8] >> (7 - (tmp_hard_buff_pos % 8))) & 1;
                buffer[symbols_read++] = bit ? 70 : -70;
                tmp_hard_buff_pos++;
            }
        }
        else
        {
            if (input_data_type == DATA_FILE)
            {
                data_in.read((char *)buffer, length);
                symbols_read = static_cast<int>(data_in.gcount());
            }
            else
                symbols_read = input_fifo->read((uint8_t *)buffer, length);
        }

        if (symbols_read < 0)
            symbols_read = 0;
        if (symbols_read < length)
            memset(buffer + symbols_read, 0, (length - symbols_read) * sizeof(int8_t));
        return symbols_read;
    }
};
