// A game made with XNA, as far as it goes without a picture to look at: it opens a window, loads
// what stands in for XNA, draws some frames and ends.
using System;
using Microsoft.Xna.Framework;
using Microsoft.Xna.Framework.Graphics;
using Microsoft.Xna.Framework.Audio;

class Game1 : Game {
    readonly GraphicsDeviceManager graphics;
    SpriteBatch batch;
    Texture2D dot;
    int frames;
    Game1() { graphics = new GraphicsDeviceManager(this); }
    protected override void LoadContent() {
        batch = new SpriteBatch(GraphicsDevice);
        dot = new Texture2D(GraphicsDevice, 1, 1);
        dot.SetData(new[] { Color.White });
    }
    protected override void Draw(GameTime time) {
        GraphicsDevice.Clear(Color.CornflowerBlue);
        batch.Begin();
        batch.Draw(dot, new Rectangle(frames, 10, 20, 20), Color.Red);
        batch.End();
        if (++frames == 30) {
            var seen = new Color[1];
            dot.GetData(seen);
            Console.WriteLine("drawn: 30 frames, " + (seen[0] == Color.White));
            Exit();
        }
        base.Draw(time);
    }
    static void Main() {
        using (var game = new Game1()) game.Run();
        Console.WriteLine("the game ended");
    }
}
