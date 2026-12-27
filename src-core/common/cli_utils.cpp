#include "cli_utils.h"
#include <cmath>
#include <limits>

nlohmann::json parse_common_flags(int argc, char *argv[], std::map<std::string, std::optional<std::type_index>> strong_types)
{
    nlohmann::json parameters;

    if (argc > 0)
    {
        for (int i = 0; i < argc; i++)
        {
            if (i != argc)
            {
                std::string flag = argv[i];

                if (flag.size() >= 2 && flag[0] == '-' && flag[1] == '-') // Detect a flag
                {
                    flag = flag.substr(2, flag.length()); // Remove the "--"

                    if (i + 1 == argc) // Check if there is a next element, if not, consider this is a switch
                    {
                        parameters[flag] = true;
                        continue;
                    }

                    std::string value = argv[i + 1]; // Get value

                    // Check if the next value is a flag as well. If so, treat as a switch and set it to true
                    if (value.size() >= 2 && value[0] == '-' && value[1] == '-')
                    {
                        parameters[flag] = true;
                        continue;
                    }

                    // Force specified flags to be parsed as the specified type
                    if (strong_types.count(flag) > 0)
                    {
                        if (strong_types[flag] == typeid(std::string))
                        {
                            parameters[flag] = value;
                            i++;
                            continue;
                        }
                    }

                    // Is this a boolean?
                    if (value == "false" || value == "true")
                    {
                        parameters[flag] = (value == "true");
                        continue;
                    }

                    try // Attempt to parse it as a number
                    {
                        if (value.find_first_not_of("0123456789.eE+-") != std::string::npos)
                            throw std::runtime_error("invalid number");
                        size_t parsed_length = 0;
                        double val = std::stod(value, &parsed_length);
                        if (parsed_length != value.size() || !std::isfinite(val))
                            throw std::runtime_error("invalid number");
                        double integral;
                        double fractional = std::modf(val, &integral);

                        constexpr double integer_limit = static_cast<double>(std::numeric_limits<long long>::max()) + 1.0;
                        if (fractional != 0 || integral < -integer_limit || integral >= integer_limit)
                            parameters[flag] = val;
                        else
                            parameters[flag] = static_cast<long long>(integral);
                    }
                    catch (std::exception &) // If it fails, parse to a string
                    {
                        parameters[flag] = value;
                    }

                    i++; // Skip the value
                }
            }
        }
    }

    return parameters;
}
