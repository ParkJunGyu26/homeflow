using HomeClimate.Collector;
using Npgsql;

var builder = Host.CreateApplicationBuilder(args);
builder.Logging.ClearProviders();
builder.Logging.AddConsole();
builder.Configuration.AddUserSecrets<Program>(optional: true);

// "Collector" is the login that may only add rows. "HomeClimate" stays for the other local tools.
var connectionString = builder.Configuration.GetConnectionString("Collector")
    ?? builder.Configuration.GetConnectionString("HomeClimate");
if (connectionString is null && builder.Configuration["Postgres:PasswordFile"] is string passwordFile)
{
    connectionString = new NpgsqlConnectionStringBuilder {
        Host = builder.Configuration["Postgres:Host"] ?? "db",
        Port = builder.Configuration.GetValue("Postgres:Port",5432),
        Database = builder.Configuration["Postgres:Database"] ?? "home_climate",
        Username = builder.Configuration["Postgres:Username"] ?? "climate_collector",
        Password = File.ReadAllText(passwordFile).TrimEnd('\r','\n')
    }.ConnectionString;
}
if (connectionString is null) throw new InvalidOperationException("Set ConnectionStrings:HomeClimate or Postgres:PasswordFile locally.");

builder.Services.AddSingleton(NpgsqlDataSource.Create(connectionString));
builder.Services.AddSingleton<RawEventStore>();
builder.Services.AddHostedService<Worker>();

var host = builder.Build();
host.Run();
