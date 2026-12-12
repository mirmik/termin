using System.Globalization;
using System.Numerics;
using System.Text.Json;
using Termin.Native;

CultureInfo.CurrentCulture = CultureInfo.InvariantCulture;
TerminCore.InitFull();
try
{
    switch (args)
    {
        case ["port", var path]: LoadPort(path); break;
        case ["beacon"]: Flash(); break;
        case ["rail"]: Measure(); break;
        case ["recorder"]: Record(); break;
        default: throw new ArgumentException("Pier.dll  port FILE.scene | beacon | rail | recorder");
    }
}
finally
{
    TerminCore.Shutdown();
}

static void LoadPort(string path)
{
    using var scene = new Scene("Гавань");
    scene.Entities.CreateEntity("Отметка");
    string text = File.ReadAllText(path);
    using var file = JsonDocument.Parse(text);
    Console.WriteLine($"Весь файл: {scene.FromJson(text)}");
    string data = file.RootElement.GetProperty("scene").GetRawText();
    Console.WriteLine($"Объект scene: {scene.FromJson(data)}");

    var lamp = scene.Entities.GetAllEntities().Single(e => e.Name == "Beacon5");
    Console.WriteLine($"{lamp.Name} {lamp.Position} {string.Join(", ", lamp.Components.Select(c => c.TypeName))}");
    using var copy = new Scene("Копия");
    Console.WriteLine($"В новой сцене: {copy.FromJson(scene.ToJson())}");
}

static void Flash()
{
    CSharpComponentRuntime.RegisterType<Beacon>("Beacon");
    using var scene = new Scene("Гавань");
    var entity = scene.Entities.CreateEntity("Огонь");
    var beacon = entity.AddComponentByName("Beacon");
    if (!beacon.IsValid) throw new InvalidOperationException("Не создан Beacon");
    beacon.SetField("period", 0.8);
    Console.WriteLine($"{beacon.TypeName} / {beacon.Kind}, T = {beacon.GetFieldDouble("period"):R}");
    scene.Mode = SceneMode.Play;
    foreach (var dt in new double[] { 0.01, 0.02, 0.03 })
        scene.Update(dt);
    scene.Mode = SceneMode.Stop;
    scene.Update(0.01);
    scene.Mode = SceneMode.Inactive;
    using var data = JsonDocument.Parse(scene.SubtreeToJson(entity));
    Console.WriteLine(data.RootElement.GetProperty("components")[0].GetProperty("data"));
    entity.Destroy();
}

static void Record()
{
    const long tick = 9_007_199_254_740_992;
    using var graph = new NativeNodeGraph();
    graph.CreateNode(new NativeNodeDescriptor
    {
        Id = "recorder",
        Kind = "Recorder",
        Title = "Самописец",
        Parameters = new Dictionary<string, NativeGraphValue>
        {
            ["start"] = NativeGraphValue.Integer(tick),
            ["stop"] = NativeGraphValue.Integer(tick + 1),
            ["gain"] = NativeGraphValue.Number(1.0),
        }
    });
    var record = graph.GetSnapshot();
    string text = graph.ToJson();
    Report("original", graph);
    using var second = new NativeNodeGraph();
    second.Replace(record);
    Report("snapshot", second);
    second.ReplaceJson(text);
    Report("json", second);
    Console.WriteLine(text);
}

static void Report(string route, NativeNodeGraph graph)
{
    var handle = graph.FindNode("recorder");
    var record = graph.GetNodeSnapshot(handle).AsDictionary()["params"].AsDictionary();
    Console.WriteLine(route + ": " + string.Join(", ", new[] { "start", "stop", "gain" }.Select(
        key => $"{key} = {record[key]} ({record[key].Kind})")));
}

static void Measure()
{
    using var scene = new Scene("Причал");
    var rail = scene.Entities.CreateEntity("Рельс");
    var head = scene.Entities.CreateEntity("Каретка");
    head.SetParent(rail);
    var m = new double[16];
    Console.WriteLine("origin_m,target_mm,local_mm,world_mm,relative_mm");
    foreach (int origin in new[] { 0, 10000, 100000, 1000000, 5000000 })
    {
        rail.Position = new Vector3(origin, 0, 0);
        for (int mm = 0; mm <= 250; ++mm)
        {
            head.Position = new Vector3(mm / 1000f, 0, 0);
            double local = head.Position.X;
            double world = head.WorldMatrix.Translation.X;
            TerminCore.EntityPoolGetWorldMatrix(head.Pool.Handle, head.Id, m);
            double relative = m[12] - origin;
            Console.WriteLine($"{origin},{mm},{local * 1000:R},{(world - origin) * 1000:R},{relative * 1000:R}");
        }
    }
}

public sealed class Beacon : CSharpComponent
{
    [InspectField("period", Min = 0.1, Max = 5)]
    public double Period { get; set; } = 1;

    protected override void OnAddedToEntity() => Console.WriteLine("entity +");
    protected override void OnAdded() => Console.WriteLine("added");
    protected override void OnSceneActive() => Console.WriteLine("active");
    protected override void OnStart() => Console.WriteLine($"start {Period:R}");
    protected override void OnFixedUpdate(float dt) => Console.WriteLine($"fixed {dt:R}");
    protected override void OnUpdate(float dt) => Console.WriteLine($"update {dt:R}");
    protected override void OnLateUpdate(float dt) => Console.WriteLine($"late {dt:R}");
    protected override void OnSceneInactive() => Console.WriteLine("inactive");
    protected override void OnDestroy() => Console.WriteLine("destroy");
    protected override void OnRemoved() => Console.WriteLine("removed");
    protected override void OnRemovedFromEntity() => Console.WriteLine("entity -");
}
