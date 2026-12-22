#!/usr/bin/env python3
"""Build the experimental Wrist R1 ISP32 IQ from the RV1106 SDK template."""
import json
import sys
from pathlib import Path

def tune(iq):
    sensor = iq["sensor_calib"]
    sensor["resolution"] = {"width": 1600, "height": 1200}
    sensor["Gain2Reg"]["GainRange"] = [1, 12, 32, 0, 1, 32, 384]
    sensor["Time2Reg"]["fCoeff"] = [0, 0, 1, 0.5]
    sensor["CISGainSet"]["CISAgainRange"]["Max"] = 12
    sensor["CISGainSet"]["CISDgainRange"]["Max"] = 1
    sensor["CISTimeSet"]["Linear"]["CISLinTimeRegMaxFac"]["fCoeff"] = [1, 18]
    sensor["CISHdrSet"]["hdr_en"] = 0
    sensor["CISMinFps"] = 20
    for sub in iq["main_scene"][0]["sub_scene"]:
        s = sub["scene_isp32"]
        common = s["ae_calib"]["CommCtrl"]
        common["AecFrameRateMode"] = {"isFpsFix": 1, "FpsValue": 0}
        common["AecGridWeight"] = [
            3 if (x-7)**2 + (y-7)**2 < 32 else 1
            for y in range(15) for x in range(15)]
        ae = s["ae_calib"]["LinearAeCtrl"]
        ae["InitExp"].update(InitTimeValue=0.01, InitGainValue=2)
        ae["Route"].update(TimeDot=[0, .01, .01, .01, .01, .01],
                           GainDot=[1, 1, 2, 4, 8, 12])
        ae["DySetpoint"].update(ExpLevel=[0, .01, .02, .04, .08, .12],
                                DySetpoint=[48, 46, 44, 42, 39, 36])
        # The RAW10 black pedestal is approximately 64, BLC0 works in 12 bits.
        blc = s["ablcV32_calib"]["Blc0TuningPara"]["BLC_Data"]
        for channel in ("R_Channel", "Gr_Channel", "Gb_Channel", "B_Channel"):
            blc[channel] = [256] * len(blc[channel])
        # Never apply the donor lens shading map to the fisheye.
        s["lsc_v2"]["common"]["enable"] = 0
        for res in s["lsc_v2"]["common"]["resolutionAll"]:
            res.update(name="1600x1200", lsc_sect_size_x=[100]*16,
                       lsc_sect_size_y=[75]*16)
        s["wb_v32"]["control"].update(byPass=0, mode="CALIB_WB_MODE_AUTO")
        s["wb_v32"]["autoPara"]["lscBypass"] = 1
        s["ccm_calib_v2"]["control"]["enable"] = 1
        # Pull donor color matrices toward identity until chart calibration.
        for matrix in s["ccm_calib_v2"]["TuningPara"]["matrixAll"]:
            matrix["ccMatrix"] = [round(.55*v + (.45 if i % 4 == 0 else 0), 5)
                                  for i, v in enumerate(matrix["ccMatrix"])]
        for key in ("bayer2dnr_v23", "bayertnr_v23", "ynr_v22", "cnr_v30"):
            s[key]["TuningPara"]["enable"] = 1
        s["cproc"]["param"].update(saturation=124, contrast=128)
    return iq

if __name__ == "__main__":
    data = json.loads(Path(sys.argv[1]).read_text())
    Path(sys.argv[2]).write_text(json.dumps(tune(data), indent=2) + "\n")
