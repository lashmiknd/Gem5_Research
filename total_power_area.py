import re

def parse_dsent_results(file_path):
    total_dynamic_power = 0.0
    total_leakage_power = 0.0
    total_area = 0.0

    in_area_section = False  # Flag to track when we are in the Area section

    with open(file_path, 'r') as file:
        for line in file:
            line = line.strip()

            # Check if the line contains "Dynamic power" and extract the value using regex
            if "Dynamic power" in line:
                try:
                    # Use regex to extract the numeric value in the line, handling cases with complex formatting
                    dynamic_match = re.search(r"Dynamic power:\s*([\d\.\-eE+]+)", line)
                    if dynamic_match:
                        power_value = float(dynamic_match.group(1))
                        total_dynamic_power += power_value
                except (IndexError, ValueError) as e:
                    print(f"Error parsing dynamic power line: {line} - {e}")

            # Check if the line contains "Leakage power" and extract the value using regex
            elif "Leakage power" in line:
                try:
                    leakage_match = re.search(r"Leakage power:\s*([\d\.\-eE+]+)", line)
                    if leakage_match:
                        leakage_value = float(leakage_match.group(1))
                        total_leakage_power += leakage_value
                except (IndexError, ValueError) as e:
                    print(f"Error parsing leakage power line: {line} - {e}")

            # Check for the start of the Area section
            elif "Area:" in line:
                in_area_section = True

            # If we are in the Area section, sum up the area components
            elif in_area_section and any(keyword in line for keyword in ["Buffer", "Crossbar", "Switch allocator", "Other"]):
                try:
                    area_value = float(line.split(":")[1].strip().split()[0])
                    total_area += area_value
                except (IndexError, ValueError) as e:
                    print(f"Error parsing area line: {line} - {e}")

            # End of the Area section
            elif in_area_section and line == "":
                in_area_section = False

    total_power = total_dynamic_power + total_leakage_power

    return total_dynamic_power, total_leakage_power, total_power, total_area


# Provide the path to your dsent_result.txt file
file_path = 'dsent_result.txt'

# Parse the results and calculate total power and area
total_dynamic_power, total_leakage_power, total_power, total_area = parse_dsent_results(file_path)

# Display the results
print(f"Total Dynamic Power: {total_dynamic_power:.6e} W")
print(f"Total Leakage Power: {total_leakage_power:.6e} W")
print(f"Total Power: {total_power:.6e} W")
print(f"Total Area: {total_area:.6e} m²")

