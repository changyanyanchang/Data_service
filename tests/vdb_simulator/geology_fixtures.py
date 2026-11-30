"""Independent, invented A01/A02 exchange records for the registered simulator models.

Keys are A02 column C wire names. Numeric depths are metres, times milliseconds,
and the record-array/date profiles are local registrations. No production encoder
or sample from an external environment is used to construct the expected records.
"""

# A01 H/I/J. Lack of a direction is kept independently of the payload it uses.
NO_SCENE = {"VDB_17", "VDB_308", "VDB_314"}
NO_UPLOAD = {"VDB_308", "VDB_314"}


def geology_records():
    well = {"Well_Name": "SYN-01", "Wellbore_Name": "SIDE-1"}
    # EPSG:32650 to EPSG:4326 control pairs, rounded to the A02 six decimal places.
    geographic = {"Longitude": 117.015039, "Latitude": 30.014668}
    xy = {"X": 501450.25, "Y": 3320410.75}
    point = {**geographic, **xy}
    next_point = {"Longitude": 117.016047, "Latitude": 30.015166, "X": 501547.5, "Y": 3320466.0}
    interval = {**well, "Top_MD": 140.5, "Bottom_MD": 155.0}
    # Each tuple supplies mixed, distinct observations where order or identity matters.
    polygon = {"Strata_Name": "SYN-H1", "Fault_Name": "SYN-BOUNDARY", "Fault_Property": "normal"}
    return {
        1: [{**well, "UWI": "SYN-UWI-01", **point, "Well_Path_Type": "定向井",
             "Well_type": "评价井", "Drilled_MD": 601.25, "Surface_Elevation": 12.75, "KB": 18.5,
             "Horizontal_coordinate_system": "EPSG:32650", "Coord_Units": "m",
             "Oilfield_Name": "合成工区", "Spud_Date": "2020-03-01", "Drilled_Date": "2020-03-17",
             "Symbol": "SYN-WELL"}],
        3: [{**well, "Strata_Name": "SYN-B", "STRATA_LEVEL": "段", "MD": 140.5, "Bottom_MD": 155,
             "TOP_TVD": 139.25, "Bottom_TVD": 153.45, "Measure_Thickness": 14.5,
             "Vertical_Thickness": 14.2, "Strata_Contact": "整合", **geographic}],
        4: [{**well, "MD": 140.5, "INCL": 11.125, "AZIM": 270.75, "TVD": 139.25,
             "DX": -12.5, "DY": 2.25, "Coord_X": 501450.25, "Coord_Y": 3320410.75, "Z": -126.50,
             "Hor_Branch_Num": 1},
            {**well, "MD": 155.0, "INCL": 12.625, "AZIM": 271.25, "TVD": 153.45,
             "DX": -15.45, "DY": 2.31, "Coord_X": 501447.3, "Coord_Y": 3320410.81, "Z": -140.7,
             "Hor_Branch_Num": 1}],
        7: [{**interval, "Coring_Times": 2, "Strata_Name": "SYN-B", "Core_Length": 13.05,
             "Footage": 14.5, "Yield": 90.0, "Description": "合成细砂岩段"}],
        11: [{**well, "MD": 145.25, "Sample_No": "CORE-001", "Core_SN": "RUN-02",
              "Lithology": "细砂岩", "Porosity": 17.35, "Permeability": 1.2345,
              "Permeability_V": 0.025, "So": 32.0, "Sw": 68.0, "Rock_Density": 2.36,
              "Grain_Density": 2.65, "Carbonate": 4.5}],
        2034: [{**well, "Sample_Depth": 145.25, "Sample_No": "MICP-001", "Model_Length": 3.125,
                "Model_Diameter": 2.5, "Porosity": 17.345, "Irreducible_Water_Saturation": 26.5,
                "Displacement_Pressure": 0.0625, "Mean_Pore_Throat_Radius": 1.2345,
                "Median_Pore_Throat_Radius": 0.875, "Analysis_Date": "2020-04-08",
                "Analysis_Unit": "合成实验室"}],
        6: [{**well, "MD": 143.25, "Lithology": "灰岩", "Coring_double": 1,
             "Core_Description": "合成浅灰色井壁岩心"}],
        16: [{**well, "TD_NAME": "SYN-TD", "MD": 140.5, "TVDSS": 126.5, "TWT": 128.125},
             {**well, "TD_NAME": "SYN-TD", "MD": 155.0, "TVDSS": 140.7, "TWT": 140.875}],
        8: [{**interval, "Layer_Name": "SYN-B", "Conclusion": "含水层", "Porosity": 17.2}],
        10: [{**interval, "Strata_Name": "SYN-B", "Conclusion": "显示段",
              "Lithology": "粉砂岩", "Lith_Desc": "合成灰色薄层粉砂岩"}],
        18: [{**interval, "Oil_bearing": "油迹", "Color": "棕灰", "Lithology": "泥质粉砂岩"}],
        15: [{**interval, "Lithology": "细砂岩", "Bedding": "交错层理", "Color": "灰白"}],
        301: [{**point, "Fault_Name": "SYN-F3", "Survey_Name": "SYN-3D", "Index": 1.0,
               "Inline": "001", "Crossline": "020", "Z": 410.25},
              {**next_point, "Fault_Name": "SYN-F3", "Survey_Name": "SYN-3D", "Index": 2.0,
               "Inline": "002", "Crossline": "021", "Z": 414.75}],
        303: [{**point, "Fault_Name": "SYN-F2", "Line_Name": "SYN-LINE-02", "Index": 1, "Trace": "0007", "Z": 402.5},
              {**next_point, "Fault_Name": "SYN-F2", "Line_Name": "SYN-LINE-02", "Index": 2, "Trace": "0008", "Z": 406.75}],
        308: [{**polygon, **p, "Index": i} for i,p in enumerate(
            (point, next_point, {**geographic, "Latitude": 30.016168, "X": 501450.25, "Y": 3320577.0}, point), 1)],
        313: [{**point, "Strata_Name": "SYN-H3", "Survey_Name": "SYN-3D", "Inline": "001", "Crossline": "020", "Z": 415.25},
              {**next_point, "Strata_Name": "SYN-H3", "Survey_Name": "SYN-3D", "Inline": "002", "Crossline": "021", "Z": 418.75}],
        # A01!S142 and A02 disagree on Z unit. Optional untyped label cells in
        # this worksheet are omitted. Keep raw Z and external survey ownership.
        314: [{**point, "Strata_Name": "SYN-HD", "Z": 600.25},
              {**next_point, "Strata_Name": "SYN-HD", "Z": 603.75}],
        315: [{**point, "Strata_Name": "SYN-H2", "Line_Name": "SYN-LINE-02", "Trace": "0007", "Z": 400.25},
              {**next_point, "Strata_Name": "SYN-H2", "Line_Name": "SYN-LINE-02", "Trace": "0008", "Z": 405.75}],
        17: [{**interval, "Facies_Name": "分流河道", "Facies_Code": "F-07", "Description": "合成河道砂"}],
    }
