from pxr import Usd

stage = Usd.Stage.Open("scene.xml")
info = stage.GetRootLayer().customLayerData["mitsuba"]
print("version:", info["version"])
for message in info.get("dropped", []):
    print("dropped:", message)
for message in info.get("notes", []):
    print("note:", message)
