from pxr import Usd

stage = Usd.Stage.CreateNew("shot.usda")
stage.DefinePrim("/World/Set").GetReferences().AddReference("scene.xml")
stage.GetRootLayer().Save()
